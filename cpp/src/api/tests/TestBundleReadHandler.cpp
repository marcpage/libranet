#include <gtest/gtest.h>
#include <algorithm>
#include <chrono>
#include <cstddef>
#include <future>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "api/BundleReadHandler.hpp"
#include "bundle/FileReader.hpp"
#include "bundle/PartPath.hpp"
#include "bundle/Reader.hpp"
#include "crypto/IEncryptKey.hpp"
#include "crypto/IHasher.hpp"
#include "http/Request.hpp"
#include "http/Response.hpp"
#include "logger/Logger.hpp"
#include "msg/Channel.hpp"
#include "msg/Message.hpp"
#include "net/Address.hpp"
#include "storage/Arrivals.hpp"
#include "storage/DataDir.hpp"
#include "storage/DataNotFound.hpp"
#include "storage/DataRequested.hpp"
#include "storage/DataStored.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"
#include "storage/tests/Fixtures.hpp"
#include "types/Converter.hpp"
#include "types/Json.hpp"
#include "web/ConnectionInfo.hpp"

using api::BundleReadHandler;
using bundle::FileReader;
using bundle::PartPath;
using bundle::Reader;
using crypto::IEncryptKey;
using crypto::IHasher;
using http::Request;
using http::Response;
using logger::Logger;
using msg::Channel;
using net::Address;
using storage::Arrivals;
using storage::DataDir;
using storage::DataNotFound;
using storage::DataRequested;
using storage::DataStored;
using storage::IDataSource;
using storage::Identifier;
using types::Converter;
using types::Json;
using web::ConnectionInfo;
using namespace std::chrono_literals;

// The tests only take these, which the handler posts from another file, so
// nothing here would make their messages' virtual to_string(), which next<>()
// casts to.
template class msg::Message<DataNotFound>;
template class msg::Message<DataRequested>;

namespace {

// Far longer than anything here takes.
constexpr auto patience = 30s;

// When a client is told to ask again, unless a test says otherwise.
constexpr FileReader::Milliseconds usual_retry_after_ms = 5s;

// The parts of the tests' film, and the film.
constexpr std::string_view first_part = "first part, ";
constexpr std::string_view second_part = "second part";
constexpr std::string_view film = "first part, second part";

constexpr std::string_view immutable = "public, max-age=31536000, immutable";
constexpr int whole_file = 200;
constexpr int found = 302;
constexpr int bad_request = 400;
constexpr std::string_view unusable_bundle = "https://libranet.org/problems/unusable-bundle";
constexpr std::string_view invalid_address =
    "https://libranet.org/problems/invalid-content-address";

// The cipher a bundle stored encrypted is named with, an IV, and how one is
// named after the cipher.
constexpr std::string_view cipher = "AES256-CBC";
constexpr std::string_view iv_hex = "000102030405060708090a0b0c0d0e0f";
constexpr std::string_view cipher_with_iv = "AES256-CBC-IV:000102030405060708090a0b0c0d0e0f";

// "a photo", as the Python node imports it encrypted: the identifier the
// import answers, and what is stored of its file bundle and of its one part.
constexpr std::string_view photo = "a photo";
constexpr std::string_view photo_bundle =
    "sha256/5c7e33113f1d030352753cc5f84db1595d0fbfd3245907b270bfcb6cc867d4cd/AES256-CBC/"
    "178005d82263ead3e906cdeaa0bb3f97f33d18a1d56ad76f740fe0011dad6b9e";
constexpr std::string_view photo_bundle_ciphertext =
    "af26539ebb4b95982f771223cc2c79de490af60ddffcc1045e400a43df037454d324bbfbd1fc4a76"
    "bfa912a649095f5293bd7c93a1ec3c03093a820d9638b2ffc12ec8c63d34da4b71b1f3b36c94d547"
    "6ad57d8c18a25035f2c498816008315643a9ca82c77beb5dbf1943c81d410a209159bcfa5f00c616"
    "0363b71779b628aa0aaadac8d83444117ccdcb6a6e3c9156119582ba660955ee31d395eaf14836b4"
    "72576264af57fa1b3b54b682fbd614ae57c9c3707337c0aaa0a26881c07bfbca";
constexpr std::string_view photo_part_ciphertext = "5f8cc1d4795fbb25741baf921ff22c9e";

Identifier id_of(std::string_view text) {
    return Identifier::of(Converter::bytes_of(text));
}

// The bytes that lowercase hex names.
std::vector<std::byte> bytes(std::string_view hex) {
    constexpr std::size_t digits_per_byte = 2;
    std::vector<std::byte> data;

    for (std::size_t start = 0; start < hex.size(); start += digits_per_byte) {
        data.push_back(
            static_cast<std::byte>(Converter::parse_hex(hex.substr(start, digits_per_byte))));
    }

    return data;
}

// The key text is encrypted under, in hex (BundleSpecification §7.2).
std::string key_of(std::string_view text) {
    return Converter::hex_of(IHasher::Sha256()->digest(Converter::bytes_of(text)));
}

// What text encrypts to under its key, with the IV vector_hex names, or, for
// none, one of zeros.
std::string encrypted(std::string_view text, std::string_view vector_hex = "") {
    const auto key = IEncryptKey::Aes(bytes(key_of(text)), IEncryptKey::AesMode::Cbc,
                                      IEncryptKey::AesPadding::Pkcs7);

    return Converter::text_of(key->encrypt(text, bytes(vector_hex)));
}

std::string in_quotes(std::string_view text) {
    return "\"" + std::string(text) + "\"";
}

// The JSON of a file that joins parts, recorded in full.
std::string file_json(const std::vector<std::string_view>& parts) {
    std::string paths;
    std::string sizes;
    std::string whole;

    for (const auto part : parts) {
        const std::string comma = paths.empty() ? "" : ", ";

        paths += comma + in_quotes(id_of(part).to_string());
        sizes += comma + std::to_string(part.size());
        whole += part;
    }

    return R"({"contents": [)" + paths + R"(], "sizes": [)" + sizes
           + R"(], "metadata": {"size": )" + std::to_string(whole.size())
           + R"(, "algorithm": "sha256", "hash": ")" + id_of(whole).hash() + R"("}})";
}

// How what is stored encrypted as identifier is named with its key.
std::string with_key(const Identifier& identifier, std::string_view key,
                     std::string_view named_cipher = cipher) {
    return identifier.to_string() + "/" + std::string(named_cipher) + "/" + std::string(key);
}

std::string film_json() {
    return file_json({first_part, second_part});
}

// The JSON of a file of the film's first part alone, with members, such as its
// sizes, beside its contents.
std::string first_part_json(const std::string& members) {
    return R"({"contents": [)" + in_quotes(id_of(first_part).to_string()) + "], " + members + "}";
}

std::string film_tag() {
    return in_quotes("sha256-" + id_of(film).hash());
}

std::string link_json(std::string_view target) {
    return R"({"contents": )" + in_quotes(target) + "}";
}

// The JSON of a directory of entries, each a path and its JSON, that extends
// what extensions name.
std::string directory_json(const std::vector<std::pair<std::string, std::string>>& entries,
                           const std::vector<Identifier>& extensions = {}) {
    std::string contents;
    std::string names;

    for (const auto& [path, json] : entries) {
        contents += (contents.empty() ? "" : ", ") + in_quotes(path) + ": " + json;
    }

    for (const auto& extension : extensions) {
        names += (names.empty() ? "" : ", ") + in_quotes(extension.to_string());
    }

    return R"({"contents": {)" + contents + R"(}, "extensions": [)" + names + "]}";
}

// A directory of a film, a playlist, and links to them.
std::string library_json() {
    return directory_json({
        {"Film (2001)/film.mp4", film_json()},
        {"Film (2001)/extras/trailer.mp4", R"({"contents": []})"},
        {"Film (2001)-notes.txt", R"({"contents": [], "sizes": []})"},
        {"playlist.json", R"({"contents": ["sha256/aa"], "metadata": {"size": 412}})"},
        {"latest", link_json("Film (2001)")},
        {"links/film", link_json("../latest/extras/../film.mp4")},
        {"links/top", link_json("./..")},
        {"empty", "{}"},
    });
}

// Fails to read anything it does not hold, as a failing disk does.
class FailingSource : public fixtures::MemorySource {
public:
    [[nodiscard]] std::optional<Data> get(const Identifier& identifier) const override {
        auto data = MemorySource::get(identifier);

        if (!data) {
            throw std::system_error(std::make_error_code(std::errc::io_error));
        }

        return data;
    }
};

// Keeps what is logged, at every level the handler logs at, until it goes.
class KeptLog {
public:
    KeptLog() {
        Logger::remove_all_outputs();
        Logger::add_output(std::make_unique<fixtures::KeepingOutput>(m_lines));
        Logger::reset_levels(Logger::Level::Debug);
    }

    ~KeptLog() {
        Logger::remove_all_outputs();
    }

    KeptLog(const KeptLog&) = delete;
    KeptLog& operator=(const KeptLog&) = delete;
    KeptLog(KeptLog&&) = delete;
    KeptLog& operator=(KeptLog&&) = delete;

    [[nodiscard]] bool shows(std::string_view text) const {
        return std::any_of(m_lines->begin(), m_lines->end(), [text](const std::string& line) {
            return line.find(text) != std::string::npos;
        });
    }

private:
    std::shared_ptr<std::vector<std::string>> m_lines =
        std::make_shared<std::vector<std::string>>();
};

// What was answered: its head, and the body it sends, whichever way.
class Answer {
public:
    Answer(Response response, std::string body, std::size_t length)
        : m_response(std::move(response))
        , m_body(std::move(body))
        , m_length(length) {}

    [[nodiscard]] int status() const {
        return m_response.status_code();
    }

    // The header name, or "" when there is none.
    [[nodiscard]] std::string header(std::string_view name) const {
        return std::string(m_response.headers().get(name, ""));
    }

    [[nodiscard]] const std::string& body() const noexcept {
        return m_body;
    }

    // How long it says a body sent as it is read is.
    [[nodiscard]] std::size_t length() const noexcept {
        return m_length;
    }

    [[nodiscard]] std::string problem() const {
        return Json::parse(m_body).at("type").string();
    }

private:
    Response m_response;
    std::string m_body;
    std::size_t m_length;
};

// A connection from a client, as the server would hand over.
ConnectionInfo connection() {
    constexpr Address::Port remote_port = 50'000;
    constexpr Address::Port local_port = 8'080;

    return {Address("192.0.2.1", remote_port), Address("198.51.100.1", local_port)};
}

Request request_of(const std::string& method, const std::string& uri) {
    Request request;

    request.set_method(method);
    request.set_uri(uri);
    return request;
}

// Each test has a store in a directory of its own, holding nothing, and a
// handler that waits for nothing it lacks.
class BundleReadHandlerTest : public testing::Test {
protected:
    // Stores text, telling whoever waits for it.
    Identifier put(std::string_view text) const {
        auto identifier = id_of(text);

        m_store->put(identifier, Converter::bytes_of(text));
        Channel::post(DataStored::name, DataStored{identifier, std::nullopt, text.size()});
        return identifier;
    }

    // Stores the library, and the film's parts.
    [[nodiscard]] Identifier put_library() const {
        (void)put(first_part);
        (void)put(second_part);
        return put(library_json());
    }

    // Stores the library encrypted, and the film's parts as they are, and names
    // it with its key.
    [[nodiscard]] std::string put_encrypted_library() const {
        (void)put(first_part);
        (void)put(second_part);
        return with_key(put(encrypted(library_json())), key_of(library_json()));
    }

    // Has requests wait up to wait_ms for what is lacked, asking again after
    // retry_after_ms.
    void wait_for(FileReader::Milliseconds wait_ms,
                  FileReader::Milliseconds retry_after_ms = usual_retry_after_ms) {
        m_handler = std::make_unique<BundleReadHandler>(m_store, m_arrivals, Reader::Limits{},
                                                        parts(wait_ms, retry_after_ms));
    }

    [[nodiscard]] static FileReader::Settings parts(FileReader::Milliseconds wait_ms,
                                                    FileReader::Milliseconds retry_after_ms) {
        FileReader::Settings settings;

        settings.part_wait_ms = wait_ms;
        settings.retry_after_ms = retry_after_ms;
        return settings;
    }

    [[nodiscard]] Answer answer_to(const Request& request) const {
        auto client = connection();
        Response response;

        (*m_handler)(request, response, client);

        const auto sent = client.take_body();

        if (!sent) {
            return {response, std::string(response.body()), 0};
        }

        // The server reads no body for a HEAD.
        auto body = "HEAD" == request.method()
                        ? ""
                        : Converter::text_of(sent->reader->read_exact(sent->length));

        return {response, std::move(body), sent->length};
    }

    [[nodiscard]] Answer answer_to(const std::string& method, const std::string& uri) const {
        return answer_to(request_of(method, uri));
    }

    [[nodiscard]] Answer read(const Identifier& bundle, const std::string& path) const {
        return read(bundle.to_string(), path);
    }

    [[nodiscard]] Answer read(const std::string& bundle, const std::string& path) const {
        return answer_to("GET", "/data/" + bundle + "/" + path);
    }

    // What answers a file bundle's own file being read with a Range of range,
    // and an If-Range of if_range unless that is empty.
    [[nodiscard]] Answer read_range(const Identifier& bundle, const std::string& range,
                                    const std::string& if_range = "") const {
        auto request = request_of("GET", "/data/" + bundle.to_string() + "/");

        request.headers().set("Range", range);

        if (!if_range.empty()) {
            request.headers().set("If-Range", if_range);
        }

        return answer_to(request);
    }

    // Stores the film as a file bundle, and its parts.
    [[nodiscard]] Identifier put_film() const {
        (void)put(first_part);
        (void)put(second_part);
        return put(film_json());
    }

    // Where a read is redirected to, in bundle, or its status when it is not.
    [[nodiscard]] std::string redirect(const Identifier& bundle, const std::string& path) const {
        const auto answer = read(bundle, path);
        const auto location = answer.header("Location");
        const auto root = "/data/" + bundle.to_string() + "/";

        if (found != answer.status() || 0 != location.rfind(root, 0)) {
            return std::to_string(answer.status()) + " " + location;
        }

        return location.substr(root.size());
    }

    [[nodiscard]] Arrivals& arrivals() noexcept {
        return m_arrivals;
    }

    [[nodiscard]] const IDataSource::Ptr& store() const noexcept {
        return m_store;
    }

private:
    fixtures::ScratchDirectory m_directory;
    IDataSource::Ptr m_store = DataDir::create(m_directory.path());
    Arrivals m_arrivals;
    std::unique_ptr<BundleReadHandler> m_handler = std::make_unique<BundleReadHandler>(
        m_store, m_arrivals, Reader::Limits{}, parts(0ms, usual_retry_after_ms));
};

// Whether answer has what every answer has, and is kept only if it is no
// error.
void expect_sandboxed(const Answer& answer) {
    EXPECT_EQ(answer.header("Content-Security-Policy"), "sandbox");
    EXPECT_EQ(answer.header("X-Content-Type-Options"), "nosniff");
    EXPECT_EQ(answer.header("Cache-Control") == immutable, answer.status() < 400);
}

// Whether answer is a 400 with problem, which does not show key.
bool is_refusal(const Answer& answer, std::string_view problem, std::string_view key) {
    return bad_request == answer.status() && problem == answer.problem()
           && answer.body().find(key) == std::string::npos;
}

// Whether answer is the whole film, as though no range of it was asked for.
bool is_whole_film(const Answer& answer) {
    return whole_file == answer.status() && film == answer.body()
           && answer.header("Content-Range").empty();
}

} // namespace

// MARK: Files

TEST_F(BundleReadHandlerTest, FileIsSentFromItsParts) {
    const auto answer = read(put_library(), "Film%20(2001)/film.mp4");

    EXPECT_EQ(answer.status(), 200);
    EXPECT_EQ(answer.body(), film);
    EXPECT_EQ(answer.length(), film.size());
    EXPECT_EQ(answer.header("Content-Type"), "video/mp4");
    EXPECT_EQ(answer.header("ETag"), film_tag());
    EXPECT_EQ(answer.header("Accept-Ranges"), "bytes");
    expect_sandboxed(answer);
}

TEST_F(BundleReadHandlerTest, SlashAfterAFileAddsNothing) {
    EXPECT_EQ(read(put_library(), "Film%20(2001)/film.mp4/").body(), film);
}

TEST_F(BundleReadHandlerTest, BundlesOwnContentTypeIsSent) {
    const auto bundle = put(directory_json(
        {{"song.mp4", R"({"contents": [], "metadata": {"content_type": "audio/mp4"}})"}}));

    EXPECT_EQ(read(bundle, "song.mp4").header("Content-Type"), "audio/mp4");
    EXPECT_NE(read(bundle, "").body().find(R"("content_type":"audio/mp4")"), std::string::npos);
}

TEST_F(BundleReadHandlerTest, FileBundlesOwnFileIsAtTheEmptyPath) {
    (void)put(first_part);
    (void)put(second_part);
    const auto bundle = put(film_json());

    const auto answer = read(bundle, "");

    EXPECT_EQ(answer.status(), 200);
    EXPECT_EQ(answer.body(), film);
    EXPECT_EQ(answer.header("Content-Type"), "application/octet-stream");
    EXPECT_EQ(read(bundle, "film.mp4").status(), 404);
}

TEST_F(BundleReadHandlerTest, EmptyFile) {
    const auto answer = read(put(R"({"contents": []})"), "");

    EXPECT_EQ(answer.status(), 200);
    EXPECT_EQ(answer.length(), 0U);
    EXPECT_EQ(answer.header("ETag"), "");
}

// None of the film's parts are held.
TEST_F(BundleReadHandlerTest, HeadIsAnsweredWithoutWaitingForParts) {
    const auto bundle = put(library_json());

    const auto answer =
        answer_to("HEAD", "/data/" + bundle.to_string() + "/Film%20(2001)/film.mp4");

    EXPECT_EQ(answer.status(), 200);
    EXPECT_EQ(answer.length(), film.size());
    EXPECT_EQ(answer.header("Content-Type"), "video/mp4");
    expect_sandboxed(answer);
}

TEST_F(BundleReadHandlerTest, FileThatCannotBeReadIsUnusable) {
    const auto part = in_quotes(put(first_part).to_string());
    const auto bundle = put(directory_json({
        {"algorithm", R"({"contents": ["blake3/aa"], "sizes": [1]})"},
        {"size", R"({"contents": [)" + part + R"(], "sizes": [1]})"},
        {"no size", R"({"contents": [)" + part + "]}"},
    }));

    for (const std::string path : {"algorithm", "size", "no%20size"}) {
        const auto answer = read(bundle, path);

        EXPECT_EQ(answer.status(), 400) << path;
        EXPECT_EQ(answer.problem(), unusable_bundle) << path;
        expect_sandboxed(answer);
    }
}

// The bundle is no worse for it, so it is not what is refused.
TEST_F(BundleReadHandlerTest, StoreThatFailsIsNotTheBundlesFault) {
    const auto store = std::make_shared<FailingSource>();
    const auto bundle = id_of(film_json());
    store->put(bundle, Converter::bytes_of(film_json()));
    BundleReadHandler handler(store, arrivals(), Reader::Limits{},
                              parts(0ms, usual_retry_after_ms));
    const auto request = request_of("GET", "/data/" + bundle.to_string() + "/");
    auto client = connection();
    Response response;

    EXPECT_THROW(handler(request, response, client), std::system_error);
}

// MARK: Ranges

TEST_F(BundleReadHandlerTest, RangeIsSentFromThePartsItIsIn) {
    const auto answer = read_range(put_film(), "bytes=6-17");

    EXPECT_EQ(answer.status(), 206);
    EXPECT_EQ(answer.body(), "part, second");
    EXPECT_EQ(answer.length(), 12U);
    EXPECT_EQ(answer.header("Content-Range"), "bytes 6-17/23");
    EXPECT_EQ(answer.header("Accept-Ranges"), "bytes");
    EXPECT_EQ(answer.header("ETag"), film_tag());
    EXPECT_EQ(answer.header("Content-Type"), "application/octet-stream");
    expect_sandboxed(answer);
}

TEST_F(BundleReadHandlerTest, RangeOfAllOfAFileIsStillARange) {
    const auto answer = read_range(put_film(), "bytes=0-");

    EXPECT_EQ(answer.status(), 206);
    EXPECT_EQ(answer.body(), film);
    EXPECT_EQ(answer.header("Content-Range"), "bytes 0-22/23");
}

// The film's first part is not held.
TEST_F(BundleReadHandlerTest, RangeNeedsOnlyThePartsItIsIn) {
    (void)put(second_part);
    const auto bundle = put(film_json());
    Channel not_found(DataNotFound::name);

    EXPECT_EQ(read_range(bundle, "bytes=-4").body(), "part");
    EXPECT_TRUE(not_found.empty());

    const auto lacking = read_range(bundle, "bytes=0-3");

    EXPECT_EQ(lacking.status(), 503);
    EXPECT_EQ(lacking.header("Content-Range"), "");
}

// None of the film's parts are held, nor waited for.
TEST_F(BundleReadHandlerTest, RangePastTheEndIsNotSatisfiable) {
    const auto answer = read_range(put(film_json()), "bytes=23-");

    EXPECT_EQ(answer.status(), 416);
    EXPECT_EQ(answer.problem(), "about:blank");
    EXPECT_EQ(answer.header("Content-Range"), "bytes */23");
    EXPECT_EQ(answer.header("Accept-Ranges"), "bytes");
    EXPECT_EQ(answer.header("ETag"), film_tag());
    expect_sandboxed(answer);

    const auto empty = read_range(put(R"({"contents": [], "sizes": []})"), "bytes=0-");

    EXPECT_EQ(empty.status(), 416);
    EXPECT_EQ(empty.header("Content-Range"), "bytes */0");
}

TEST_F(BundleReadHandlerTest, RangeItDoesNotSendIsIgnored) {
    const auto bundle = put_film();

    for (const std::string range : {"bytes=0-1,3-4", "lines=0-1", "bytes=first", ""}) {
        EXPECT_TRUE(is_whole_film(read_range(bundle, range))) << range;
    }
}

TEST_F(BundleReadHandlerTest, IfRangeMustBeTheFilesTagExactly) {
    const auto bundle = put_film();

    EXPECT_EQ(read_range(bundle, "bytes=0-4", film_tag()).status(), 206);

    for (const auto& tag : {
             in_quotes("sha256-" + id_of("another").hash()),
             "W/" + film_tag(),
             id_of(film).hash(),
             std::string("Fri, 25 Dec 2026 00:00:00 GMT"),
         }) {
        EXPECT_TRUE(is_whole_film(read_range(bundle, "bytes=0-4", tag))) << tag;
    }

    // Nor is a range past the end refused.
    EXPECT_TRUE(is_whole_film(read_range(bundle, "bytes=23-", in_quotes("another"))));
}

TEST_F(BundleReadHandlerTest, IfRangeMatchesNoFileWithoutATag) {
    (void)put(first_part);
    const auto bundle = put(first_part_json(R"("sizes": [12])"));

    EXPECT_EQ(read_range(bundle, "bytes=0-4").body(), "first");
    EXPECT_EQ(read_range(bundle, "bytes=0-4", film_tag()).body(), first_part);
}

TEST_F(BundleReadHandlerTest, FileThatRecordsNoSizesIsSentWhole) {
    (void)put(first_part);
    const auto bundle = put(first_part_json(R"("metadata": {"size": 12})"));

    const auto answer = read_range(bundle, "bytes=0-4");

    EXPECT_EQ(answer.status(), 200);
    EXPECT_EQ(answer.body(), first_part);
    EXPECT_EQ(answer.header("Accept-Ranges"), "none");
    EXPECT_EQ(answer.header("Content-Range"), "");
}

// RFC 9110 §14.2: only a GET is sent a range.
TEST_F(BundleReadHandlerTest, HeadIsSentNoRange) {
    auto request = request_of("HEAD", "/data/" + put_film().to_string() + "/");
    request.headers().set("Range", "bytes=0-4");

    const auto answer = answer_to(request);

    EXPECT_EQ(answer.status(), 200);
    EXPECT_EQ(answer.length(), film.size());
    EXPECT_EQ(answer.header("Accept-Ranges"), "bytes");
}

// What a bundle gives as its file's hash may be any text, which must not
// reach a header unchecked, even where the range alone could be sent.
TEST_F(BundleReadHandlerTest, RangeOfAFileWhoseHashCannotBeReadIsUnusable) {
    const std::string sizes = R"("sizes": [12], "metadata": )";
    const auto unknown = sizes + R"({"algorithm": "blake3", "hash": "aa"})";
    const auto injected = sizes + R"({"algorithm": "sha256", "hash": "aa\r\nSet-Cookie: a=b"})";
    (void)put(first_part);

    for (const auto& members : {unknown, injected}) {
        const auto answer = read_range(put(first_part_json(members)), "bytes=0-4");

        EXPECT_EQ(answer.status(), 400) << members;
        EXPECT_EQ(answer.problem(), unusable_bundle) << members;
        EXPECT_EQ(answer.header("ETag"), "") << members;
    }
}

// MARK: Directories

TEST_F(BundleReadHandlerTest, RootIsListedOneLevelDeep) {
    const auto answer = read(put_library(), "");

    EXPECT_EQ(answer.status(), 200);
    EXPECT_EQ(answer.header("Content-Type"), "application/json");
    EXPECT_EQ(Json::parse(answer.body()), Json::parse(R"json({"entries": {
        "Film (2001)": {"type": "directory"},
        "Film (2001)-notes.txt": {"type": "file", "size": 0, "content_type": "text/plain"},
        "empty": {"type": "directory"},
        "latest": {"type": "symlink", "target": "Film (2001)"},
        "links": {"type": "directory"},
        "playlist.json": {"type": "file", "size": 412, "content_type": "application/json"}
    }})json"));
    expect_sandboxed(answer);
}

// With or without the "/" at its end. The trailer's size is not recorded.
TEST_F(BundleReadHandlerTest, NestedDirectoryIsListed) {
    const auto bundle = put_library();
    const auto listed = Json::parse(R"({"entries": {
        "extras": {"type": "directory"},
        "film.mp4": {"type": "file", "size": 23, "content_type": "video/mp4"}
    }})");

    EXPECT_EQ(Json::parse(read(bundle, "Film%20(2001)").body()), listed);
    EXPECT_EQ(Json::parse(read(bundle, "Film%20(2001)/").body()), listed);
    EXPECT_EQ(Json::parse(read(bundle, "Film%20(2001)/extras").body()), Json::parse(R"({"entries": {
        "trailer.mp4": {"type": "file", "content_type": "video/mp4"}
    }})"));
    EXPECT_EQ(read(bundle, "empty").body(), R"({"entries":{}})");
}

TEST_F(BundleReadHandlerTest, EmptyDirectoryHasARoot) {
    EXPECT_EQ(read(put(directory_json({})), "").body(), R"({"entries":{}})");
}

TEST_F(BundleReadHandlerTest, SizeTooLargeForAJsonIntegerIsLeftOut) {
    const std::string vast = R"({"contents": ["sha256/aa", "sha256/bb"],
        "sizes": [9223372036854775807, 1]})";
    const auto bundle = put(directory_json({{"vast", vast}}));

    EXPECT_FALSE(Json::parse(read(bundle, "").body()).at("entries").at("vast").has("size"));
}

TEST_F(BundleReadHandlerTest, ExtensionsAreReadInto) {
    const std::string file = R"({"contents": []})";
    const auto extension = put(directory_json({{"beneath.txt", file}}));
    const auto bundle = put(directory_json({{"top.txt", file}}, {extension}));

    EXPECT_EQ(read(bundle, "beneath.txt").status(), 200);
}

TEST_F(BundleReadHandlerTest, WhatIsNotThereIsNotFound) {
    const auto bundle = put_library();

    const std::vector<std::string> paths = {
        "nothing",
        "Film",
        "Film%20(2001)/film.mp4/more",
        "Film%20(2001)/film.mp4/../film.mp4",
        "Film%20(2001)//film.mp4",
        "./playlist.json",
        "a%00b",
        "%FF",
    };

    for (const auto& path : paths) {
        const auto answer = read(bundle, path);

        EXPECT_EQ(answer.status(), 404) << path;
        expect_sandboxed(answer);
    }
}

// MARK: Symlinks

TEST_F(BundleReadHandlerTest, SymlinkIsRedirectedToWhereItLeads) {
    const auto bundle = put_library();

    EXPECT_EQ(redirect(bundle, "latest"), "Film%20%282001%29/");
    EXPECT_EQ(redirect(bundle, "latest/film.mp4"), "Film%20%282001%29/film.mp4");
    EXPECT_EQ(redirect(bundle, "links/film"), "Film%20%282001%29/film.mp4");
    EXPECT_EQ(redirect(bundle, "links/top"), "");
    EXPECT_EQ(redirect(bundle, "links/top/playlist.json"), "playlist.json");
    expect_sandboxed(read(bundle, "latest"));
}

TEST_F(BundleReadHandlerTest, SymlinkThatLeadsNowhereIsNotFound) {
    const std::string long_target(5'000, '.');
    const auto bundle = put(directory_json({
        {"file", R"({"contents": []})"},
        {"loop", link_json("loop")},
        {"there", link_json("back")},
        {"back", link_json("there")},
        {"outside", link_json("../outside")},
        {"dangling", link_json("missing")},
        {"past", link_json("file/")},
        {"long", link_json("./" + long_target + "/../file")},
        {long_target + "x", R"({"contents": []})"},
    }));

    for (const std::string path :
         {"loop", "there", "outside", "dangling", "dangling/file", "past", "long"}) {
        EXPECT_EQ(read(bundle, path).status(), 404) << path;
    }
}

// MARK: Encrypted bundles

TEST_F(BundleReadHandlerTest, EncryptedBundleIsReadWithItsKey) {
    const auto bundle = put_encrypted_library();

    const auto file = read(bundle, "Film%20(2001)/film.mp4");

    EXPECT_EQ(file.status(), 200);
    EXPECT_EQ(file.body(), film);
    EXPECT_EQ(file.header("Content-Type"), "video/mp4");
    EXPECT_EQ(file.header("ETag"), film_tag());
    expect_sandboxed(file);
    EXPECT_EQ(read(bundle, "nothing").status(), 404);
}

// HttpApi §12.1, unlike one named by its identifier alone.
TEST_F(BundleReadHandlerTest, EncryptedBundlesRootNeedsNoSlashAfterIt) {
    const auto bundle = put_encrypted_library();
    const auto listed = read(put_library(), "").body();

    EXPECT_EQ(answer_to("GET", "/data/" + bundle).body(), listed);
    EXPECT_EQ(answer_to("GET", "/data/" + bundle + "/").body(), listed);
}

TEST_F(BundleReadHandlerTest, PhotoThePythonNodeImportedEncryptedIsSent) {
    store()->put(PartPath::parse(photo_bundle).identifier(), bytes(photo_bundle_ciphertext));
    store()->put(Identifier::of(bytes(photo_part_ciphertext)), bytes(photo_part_ciphertext));

    const auto answer = read(std::string(photo_bundle), "");

    EXPECT_EQ(answer.status(), 200);
    EXPECT_EQ(answer.body(), photo);
}

TEST_F(BundleReadHandlerTest, EncryptedBundleIsReadOnlyWithItsKey) {
    const KeptLog log;
    const auto bundle = put(encrypted(library_json()));
    const auto wrong_key = key_of("another");

    // Though it was read with its key, and is kept.
    EXPECT_EQ(read(with_key(bundle, key_of(library_json())), "").status(), 200);

    for (const auto& name : {bundle.to_string(), with_key(bundle, wrong_key)}) {
        const auto answer = read(name, "");

        EXPECT_TRUE(is_refusal(answer, unusable_bundle, wrong_key)) << name << answer.body();
        expect_sandboxed(answer);
    }

    EXPECT_TRUE(log.shows(bundle.to_string()));
    EXPECT_FALSE(log.shows(wrong_key));
}

TEST_F(BundleReadHandlerTest, SymlinkInAnEncryptedBundleIsRedirectedWithItsKey) {
    const auto bundle = put_encrypted_library();

    const auto answer = read(bundle, "latest/film.mp4");

    EXPECT_EQ(answer.status(), found);
    EXPECT_EQ(answer.header("Location"), "/data/" + bundle + "/Film%20%282001%29/film.mp4");
}

// Its cipher is read as written, so its ":" must not be percent-encoded in
// where a symlink is redirected to.
TEST_F(BundleReadHandlerTest, EncryptedBundleMayNameAnIv) {
    const auto bundle = with_key(put(encrypted(library_json(), iv_hex)), key_of(library_json()),
                                 cipher_with_iv);

    const auto location = read(bundle, "links/film").header("Location");

    EXPECT_EQ(location, "/data/" + bundle + "/Film%20%282001%29/film.mp4");
    EXPECT_EQ(answer_to("HEAD", location).status(), 200);
}

// HttpApi §12.1: only a cipher the node knows, as written, and a key after it
// name a bundle stored encrypted.
TEST_F(BundleReadHandlerTest, PathWithNoCipherAndKeyIsAnEntrys) {
    const std::string key(64, 'b');
    const std::string file = R"({"contents": []})";
    const auto bundle = put(directory_json({
        {"AES256-CBC/" + key, file},
        {"AES256-CBCX/" + key, file},
        {"aes256-cbc/" + key, file},
        {"docs/AES256-CBC/" + key, file},
    }));

    for (const auto& path : {
             std::string("AES256-CBC"),
             std::string("AES256-CBC/"),
             "AES256%2DCBC/" + key,
             "AES256-CBCX/" + key,
             "aes256-cbc/" + key,
             "docs/AES256-CBC/" + key,
         }) {
        EXPECT_EQ(read(bundle, path).status(), 200) << path;
    }

    EXPECT_EQ(read(bundle, "AES256-CBC//" + key).status(), 404);
    // Read as a key, which does not decrypt it.
    EXPECT_EQ(read(bundle, "AES256-CBC/" + key).status(), 400);
}

TEST_F(BundleReadHandlerTest, KeyOrIvThatCannotBeReadIsRefusedWithoutShowingTheKey) {
    const KeptLog log;
    const std::string key(64, 'b');
    const auto part_of_key = key.substr(1);
    const auto bundle = id_of("ciphertext");
    Channel requested(DataRequested::name);

    for (const auto& name : {
             with_key(bundle, part_of_key),
             with_key(bundle, part_of_key + "z"),
             with_key(bundle, key, "AES256-CBC-IV:00"),
             with_key(bundle, key, "AES256-CBC-IV:"),
             "sha256/xyz/AES256-CBC/" + key,
             "blake3/aa/AES256-CBC/" + key,
         }) {
        const auto answer = read(name, "film.mp4");

        EXPECT_TRUE(is_refusal(answer, invalid_address, part_of_key)) << name << answer.body();
        expect_sandboxed(answer);
    }

    EXPECT_TRUE(requested.empty());
    EXPECT_TRUE(log.shows(bundle.to_string()));
    EXPECT_FALSE(log.shows(part_of_key));
}

// MARK: Refusals

TEST_F(BundleReadHandlerTest, WhatIsNotABundleIsUnusable) {
    for (const std::string text :
         {"hello", R"({"contents": "a link"})", R"({"contents": "", "signature": ""})"}) {
        const auto answer = read(put(text), "");

        EXPECT_EQ(answer.status(), 400) << text;
        EXPECT_EQ(answer.problem(), unusable_bundle) << text;
        expect_sandboxed(answer);
    }
}

TEST_F(BundleReadHandlerTest, PasswordProtectedBundleIsForbidden) {
    using namespace std::string_view_literals;
    const auto answer = read(put("\xFF\0PW-SHA256-AES256-CBC"sv), "index.html");

    EXPECT_EQ(answer.status(), 403);
    EXPECT_EQ(answer.problem(), "about:blank");
    expect_sandboxed(answer);
}

TEST_F(BundleReadHandlerTest, InvalidIdentifierIsRefused) {
    for (const std::string uri : {"/data/sha256/xyz/", "/data/blake3/aa/index.html"}) {
        const auto answer = answer_to("GET", uri);

        EXPECT_EQ(answer.status(), 400) << uri;
        EXPECT_EQ(answer.problem(), invalid_address) << uri;
        expect_sandboxed(answer);
    }
}

TEST_F(BundleReadHandlerTest, OtherPathsAreNotFound) {
    for (const std::string uri : {"/data", "/data/sha256", "/data/sha256/aa", "/movie/a/b"}) {
        EXPECT_EQ(answer_to("GET", uri).status(), 404) << uri;
    }
}

TEST_F(BundleReadHandlerTest, OtherMethodsAreNotAllowed) {
    const auto answer = answer_to("PUT", "/data/" + put_library().to_string() + "/");

    EXPECT_EQ(answer.status(), 405);
    EXPECT_EQ(answer.header("Allow"), "GET, HEAD");
    expect_sandboxed(answer);
}

TEST_F(BundleReadHandlerTest, SettingsItCannotUseAreRefused) {
    const Reader::Limits limits;

    EXPECT_THROW(BundleReadHandler(nullptr, arrivals(), limits, parts(0ms, 0ms)),
                 std::invalid_argument);
    EXPECT_THROW(BundleReadHandler(store(), arrivals(), limits, parts(-1ms, 0ms)),
                 std::invalid_argument);
    EXPECT_THROW(BundleReadHandler(store(), arrivals(), limits, parts(0ms, -1ms)),
                 std::invalid_argument);
}

// MARK: What the store lacks

// Reading a std::optional from Channel::next(), which throws when it is empty.
// NOLINTBEGIN(bugprone-unchecked-optional-access)

TEST_F(BundleReadHandlerTest, BundleNotHeldIsLookedForAndUnavailable) {
    const auto bundle = id_of(library_json());
    Channel not_found(DataNotFound::name);
    Channel requested(DataRequested::name);

    const auto answer = read(bundle, "playlist.json");

    EXPECT_EQ(answer.status(), 503);
    EXPECT_EQ(answer.problem(), "https://libranet.org/problems/content-unavailable");
    EXPECT_EQ(answer.header("Retry-After"), "5");
    EXPECT_EQ(answer.header("Cache-Control"), "no-store");
    expect_sandboxed(answer);
    EXPECT_EQ(not_found.next<DataNotFound>(0ms).value().identifier.to_string(),
              bundle.to_string());
    EXPECT_TRUE(not_found.empty());
    EXPECT_EQ(requested.next<DataRequested>(0ms).value().identifier.to_string(),
              bundle.to_string());
}

// Peers hold it as it is stored, and are never told its key.
TEST_F(BundleReadHandlerTest, EncryptedBundleNotHeldIsLookedForWithoutItsKey) {
    const auto bundle = id_of(encrypted(library_json()));
    Channel not_found(DataNotFound::name);
    Channel requested(DataRequested::name);

    EXPECT_EQ(read(with_key(bundle, key_of(library_json())), "").status(), 503);
    EXPECT_EQ(not_found.next<DataNotFound>(0ms).value().identifier.to_string(),
              bundle.to_string());
    EXPECT_EQ(requested.next<DataRequested>(0ms).value().identifier.to_string(),
              bundle.to_string());
}

TEST_F(BundleReadHandlerTest, EachExtensionNotHeldIsLookedFor) {
    const auto bundle = put(directory_json({}, {id_of("one"), id_of("two")}));
    Channel not_found(DataNotFound::name);

    EXPECT_EQ(read(bundle, "").status(), 503);
    EXPECT_EQ(not_found.next<DataNotFound>(0ms).value().identifier.to_string(),
              id_of("one").to_string());
    EXPECT_EQ(not_found.next<DataNotFound>(0ms).value().identifier.to_string(),
              id_of("two").to_string());
}

TEST_F(BundleReadHandlerTest, FirstPartNotHeldIsUnavailable) {
    const auto answer = read(put(film_json()), "");

    EXPECT_EQ(answer.status(), 503);
    EXPECT_EQ(answer.header("Retry-After"), "5");
    EXPECT_EQ(answer.length(), 0U);
    expect_sandboxed(answer);
}

// Each is stored only once it is looked for, so the request waits for each in
// turn: the bundle, the extension it names, and the file's part.
TEST_F(BundleReadHandlerTest, RequestWaitsForWhatIsLacked) {
    const auto extension = directory_json({{"film.mp4", file_json({first_part})}});
    const auto top = directory_json({}, {id_of(extension)});
    Channel not_found(DataNotFound::name);
    wait_for(patience);

    auto answer = std::async(std::launch::async,
                             [this, &top] { return read(id_of(top), "film.mp4"); });

    for (const auto text : {std::string_view(top), std::string_view(extension), first_part}) {
        const auto lacked = not_found.next<DataNotFound>(patience);

        EXPECT_EQ(lacked.value().identifier.to_string(), id_of(text).to_string());
        (void)put(text);
    }

    const auto answered = answer.get();

    EXPECT_EQ(answered.status(), 200);
    EXPECT_EQ(answered.body(), first_part);
}

TEST_F(BundleReadHandlerTest, WhatIsLackedIsAskedForAgain) {
    const auto text = directory_json({});
    const auto bundle = id_of(text);
    Channel not_found(DataNotFound::name);
    wait_for(patience, 0ms);

    auto answer = std::async(std::launch::async, [this, &bundle] { return read(bundle, ""); });

    EXPECT_TRUE(not_found.next<DataNotFound>(patience).has_value());
    EXPECT_TRUE(not_found.next<DataNotFound>(patience).has_value());
    (void)put(text);

    EXPECT_EQ(answer.get().status(), 200);
}

TEST_F(BundleReadHandlerTest, WaitingRequestIsLetGoAsTheNodeStops) {
    Channel not_found(DataNotFound::name);
    wait_for(patience, patience);
    const auto start = std::chrono::steady_clock::now();

    auto answer = std::async(std::launch::async, [this] { return read(id_of("bundle"), ""); });

    EXPECT_TRUE(not_found.next<DataNotFound>(patience).has_value());
    arrivals().stop();

    EXPECT_EQ(answer.get().status(), 503);
    EXPECT_LT(std::chrono::steady_clock::now() - start, patience);
}

// NOLINTEND(bugprone-unchecked-optional-access)
