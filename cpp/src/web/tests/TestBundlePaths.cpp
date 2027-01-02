#include <gtest/gtest.h>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>

#include "bundle/Bundle.hpp"
#include "bundle/EntryPath.hpp"
#include "bundle/FileReader.hpp"
#include "bundle/Layers.hpp"
#include "bundle/PartPath.hpp"
#include "bundle/Reader.hpp"
#include "http/Request.hpp"
#include "http/Response.hpp"
#include "msg/Channel.hpp"
#include "msg/Message.hpp"
#include "net/Address.hpp"
#include "storage/Arrivals.hpp"
#include "storage/DataNotFound.hpp"
#include "storage/DataRequested.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"
#include "storage/ShunnedContent.hpp"
#include "storage/tests/Fixtures.hpp"
#include "types/Converter.hpp"
#include "web/BundlePaths.hpp"
#include "web/ConnectionInfo.hpp"

using bundle::Bundle;
using bundle::EntryPath;
using bundle::FileReader;
using bundle::Layers;
using bundle::PartPath;
using bundle::Reader;
using fixtures::MemorySource;
using http::Request;
using http::Response;
using msg::Channel;
using net::Address;
using std::errc;
using std::holds_alternative;
using std::make_error_code;
using std::make_shared;
using std::make_unique;
using std::map;
using std::optional;
using std::string;
using std::string_view;
using std::system_error;
using std::uint64_t;
using std::unique_ptr;
using storage::Arrivals;
using storage::DataNotFound;
using storage::DataRequested;
using storage::IDataSource;
using storage::Identifier;
using storage::ShunnedContent;
using testing::Test;
using types::Converter;
using web::BundlePaths;
using web::ConnectionInfo;
using namespace std::chrono_literals;

// The tests only take these, which BundlePaths posts from another file, so
// nothing here would make their messages' virtual to_string(), which next<>()
// casts to.
template class msg::Message<DataNotFound>;
template class msg::Message<DataRequested>;

namespace {

constexpr string_view text = "some text";

Identifier id_of(string_view content) {
    return Identifier::of(Converter::bytes_of(content));
}

// A file whose one part is text, recorded as size bytes long.
Bundle::File text_file(uint64_t size = text.size()) {
    return {{id_of(text).to_string()}, Bundle::Sizes{size}, {}};
}

// docs/page.html, and links to it, to where it is, and to nothing.
const Layers::Entries& entries() {
    static const Layers::Entries all{
        {EntryPath::parse("docs/page.html"), text_file()},
        {EntryPath::parse("latest"), Bundle::Symlink("docs")},
        {EntryPath::parse("page"), Bundle::Symlink("latest/page.html")},
        {EntryPath::parse("top"), Bundle::Symlink(".")},
        {EntryPath::parse("outside"), Bundle::Symlink("../docs")},
        {EntryPath::parse("loop"), Bundle::Symlink("loop")},
    };

    return all;
}

// Where path leads among entries(): "a file at" or "a directory at" its place,
// or "nowhere".
string place_of(const string& path) {
    const auto place = BundlePaths::place_of(entries(), path);

    if (!place) {
        return "nowhere";
    }

    return (nullptr == place->file ? "a directory at " : "a file at ") + place->path;
}

// Fails to read anything, as a failing disk does.
class FailingSource : public MemorySource {
public:
    [[nodiscard]] optional<Data> get(const Identifier& /*identifier*/) const override {
        throw system_error(make_error_code(errc::io_error));
    }
};

// Each test has a store of its own, holding nothing, and waits for nothing it
// lacks.
class BundlePathsTest : public Test {
protected:
    // Reads from store from now on.
    void read_from(IDataSource::Ptr store) {
        FileReader::Settings parts;

        parts.part_wait_ms = 0ms;
        parts.shunned = m_shunned;
        m_store = std::move(store);
        m_paths = make_unique<BundlePaths>(m_store, m_arrivals, Reader::Limits{}, parts);
    }

    [[nodiscard]] Identifier put(string_view content) const {
        const auto identifier = id_of(content);

        m_store->put(identifier, Converter::bytes_of(content));
        return identifier;
    }

    void shun(const Identifier& identifier) const {
        m_shunned->shun(identifier);
    }

    [[nodiscard]] Reader::ContentsPtr contents(const Reader::Name& bundle) {
        return m_paths->contents(bundle, m_paths->deadline_from_now(), m_response);
    }

    // The body sent in answer to a GET of file, or "" when none is.
    [[nodiscard]] string sent(const Bundle::File& file) {
        constexpr Address::Port port = 8'080;
        ConnectionInfo connection(Address("192.0.2.1", port), Address("198.51.100.1", port));
        Request request;

        request.set_method("GET");
        m_paths->answer_file(file, "page.html", request, m_paths->deadline_from_now(), m_response,
                             connection);

        const auto body = connection.take_body();

        return body ? Converter::text_of(body->reader->read_exact(body->length)) : "";
    }

    [[nodiscard]] const Response& response() const noexcept {
        return m_response;
    }

    void SetUp() override {
        read_from(make_shared<MemorySource>());
    }

private:
    Arrivals m_arrivals;
    ShunnedContent::Ptr m_shunned = make_shared<ShunnedContent>();
    IDataSource::Ptr m_store;
    unique_ptr<BundlePaths> m_paths;
    Response m_response;
};

} // namespace

TEST_F(BundlePathsTest, PathLeadsToAFileOrADirectory) {
    const map<string, string> places{
        {"docs/page.html", "a file at docs/page.html"},
        {"latest/page.html", "a file at docs/page.html"},
        {"page", "a file at docs/page.html"},
        {"top/top/page", "a file at docs/page.html"},
        {"docs", "a directory at docs"},
        {"latest", "a directory at docs"},
        {"", "a directory at "},
        {"top", "a directory at "},
    };

    for (const auto& [path, place] : places) {
        EXPECT_EQ(place_of(path), place) << path;
    }
}

TEST_F(BundlePathsTest, PathThatLeadsNowhereHasNoPlace) {
    for (const string path :
         {"nothing", "doc", "docs/page.html/more", "outside", "outside/page.html", "loop", ".."}) {
        EXPECT_EQ(place_of(path), "nowhere") << path;
    }
}

// Reading a std::optional from Channel::next(), which throws when it is empty.
// NOLINTBEGIN(bugprone-unchecked-optional-access)

TEST_F(BundlePathsTest, MovedNamesThePathPercentEncodedAfterWhatIsBeforeIt) {
    Response moved;
    Response moved_beneath;

    BundlePaths::answer_moved("/a b/", moved);
    BundlePaths::answer_moved("a b", moved_beneath, "/data/x:y/");

    EXPECT_EQ(moved.status_code(), 302);
    EXPECT_EQ(moved.headers().get("Location"), "/a%20b/");
    EXPECT_EQ(moved_beneath.headers().get("Location"), "/data/x:y/a%20b");
}

TEST_F(BundlePathsTest, ContentsAreReadAndPostedAsRequested) {
    const auto bundle = put(R"({"contents": {"page.html": {"contents": []}}})");
    Channel requested(DataRequested::name);

    const auto held = contents(bundle);

    ASSERT_NE(held, nullptr);
    EXPECT_TRUE(holds_alternative<Layers::Entries>(*held));
    EXPECT_EQ(requested.next<DataRequested>(0ms).value().identifier.to_string(),
              bundle.to_string());
}

// Named to the node's other parts without its key.
TEST_F(BundlePathsTest, EncryptedBundleIsPostedByItsIdentifierAlone) {
    const auto stored = id_of("ciphertext");
    const auto bundle =
        PartPath::parse(stored.to_string() + "/AES256-CBC/" + string(64, 'b'));
    Channel requested(DataRequested::name);
    Channel not_found(DataNotFound::name);

    EXPECT_EQ(contents(bundle), nullptr);
    EXPECT_EQ(requested.next<DataRequested>(0ms).value().identifier.to_string(),
              stored.to_string());
    EXPECT_EQ(not_found.next<DataNotFound>(0ms).value().identifier.to_string(),
              stored.to_string());
}

TEST_F(BundlePathsTest, WhatTheStoreLacksIsLookedForAndUnavailable) {
    Channel not_found(DataNotFound::name);

    EXPECT_EQ(contents(id_of("a bundle")), nullptr);
    EXPECT_EQ(response().status_code(), 503);
    EXPECT_EQ(response().headers().get("Retry-After", ""), "5");
    EXPECT_EQ(not_found.next<DataNotFound>(0ms).value().identifier.to_string(),
              id_of("a bundle").to_string());
}

// NOLINTEND(bugprone-unchecked-optional-access)

TEST_F(BundlePathsTest, ShunnedBundleIsNotFoundThoughItWasRead) {
    const auto bundle = put(R"({"contents": {}})");

    EXPECT_NE(contents(bundle), nullptr);

    shun(bundle);

    const Channel requested(DataRequested::name);
    const Channel not_found(DataNotFound::name);

    EXPECT_EQ(contents(bundle), nullptr);
    EXPECT_EQ(response().status_code(), 404);
    EXPECT_TRUE(requested.empty());
    EXPECT_TRUE(not_found.empty());
}

TEST_F(BundlePathsTest, BundleWithAShunnedExtensionIsNotFoundThoughItWasRead) {
    const auto extension = put(R"({"contents": {}})");
    const auto bundle =
        put(R"({"contents": {}, "extensions": [")" + extension.to_string() + R"("]})");

    EXPECT_NE(contents(bundle), nullptr);

    shun(extension);

    const Channel not_found(DataNotFound::name);

    EXPECT_EQ(contents(bundle), nullptr);
    EXPECT_EQ(response().status_code(), 404);
    EXPECT_TRUE(not_found.empty());
}

// The list is the node's own (HttpApi §5.5).
TEST_F(BundlePathsTest, FileWithAShunnedPartIsUnusableWithoutSayingWhy) {
    shun(put(text));

    try {
        (void)sent(text_file());
        FAIL() << "The file was sent";
    } catch (const BundlePaths::Unusable& error) {
        EXPECT_EQ(string_view(error.what()).find("shun"), string_view::npos) << error.what();
    }
}

TEST_F(BundlePathsTest, FileIsSentFromItsParts) {
    EXPECT_EQ(sent(text_file()), "");
    EXPECT_EQ(response().status_code(), 503);

    (void)put(text);

    EXPECT_EQ(sent(text_file()), text);
    EXPECT_EQ(response().status_code(), 200);
    EXPECT_EQ(response().headers().get("Content-Type", ""), "text/html");
}

// Each handler answers for it in its own way.
TEST_F(BundlePathsTest, WhatTheNodeCannotReadIsUnusable) {
    constexpr uint64_t wrong_size = 1;
    const auto bundle = put("not a bundle");
    (void)put(text);

    EXPECT_THROW((void)contents(bundle), BundlePaths::Unusable);
    EXPECT_THROW((void)sent(text_file(wrong_size)), BundlePaths::Unusable);
    EXPECT_EQ(response().body(), "");
}

// The bundle is no worse for it, so it is not what is refused.
TEST_F(BundlePathsTest, StoreThatFailsIsNotTheBundlesFault) {
    read_from(make_shared<FailingSource>());

    EXPECT_THROW((void)contents(id_of("a bundle")), system_error);
    EXPECT_THROW((void)sent(text_file()), system_error);
}
