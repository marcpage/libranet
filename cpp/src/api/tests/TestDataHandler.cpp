#include <gtest/gtest.h>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "api/DataHandler.hpp"
#include "api/tests/Fixtures.hpp"
#include "http/Request.hpp"
#include "http/Response.hpp"
#include "msg/Channel.hpp"
#include "msg/Message.hpp"
#include "storage/DataNotFound.hpp"
#include "storage/DataRequested.hpp"
#include "storage/DataStored.hpp"
#include "storage/HashPrefix.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"
#include "storage/Zlib.hpp"
#include "types/Constants.hpp"
#include "types/Converter.hpp"
#include "types/Json.hpp"
#include "web/ConnectionInfo.hpp"

using api::DataHandler;
using fixtures::answer;
using fixtures::problem_type;
using fixtures::request_of;
using fixtures::status_of;
using fixtures::unsigned_connection;
using fixtures::with_signature;
using http::Request;
using http::Response;
using msg::Channel;
using std::invalid_argument;
using std::make_shared;
using std::map;
using std::nullopt;
using std::optional;
using std::pair;
using std::shared_ptr;
using std::size_t;
using std::string;
using std::string_view;
using std::to_string;
using std::uintmax_t;
using std::vector;
using storage::DataNotFound;
using storage::DataRequested;
using storage::DataStored;
using storage::HashPrefix;
using storage::IDataSource;
using storage::Identifier;
using storage::Zlib;
using types::Converter;
using types::Json;
using types::max_decompressed_content_size;
using web::ConnectionInfo;
using namespace std::chrono_literals;

// The tests only take DataStored, DataNotFound, and DataRequested, which the
// handler posts from another file, so nothing here would make their
// messages' virtual to_string(), which next<>() casts to.
template class msg::Message<DataStored>;
template class msg::Message<DataNotFound>;
template class msg::Message<DataRequested>;

namespace {

// "hello", and its SHA-256 digest, as `shasum -a 256` gives it.
constexpr string_view hello = "hello";
constexpr string_view hello_hash =
    "2cf24dba5fb0a30e26e83b2ac5b9e29e1b161e5c1fa7425e73043362938b9824";

// The id of a node, the identifier of its public key (HttpApi §11.2): here
// the SHA-256 of "abc" (FIPS 180-2 B.1).
constexpr string_view node_hash =
    "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";

// A store that keeps what it is given in memory, by identifier. put() is
// const in IDataSource, so what it keeps is mutable.
class MemoryStore : public IDataSource {
public:
    [[nodiscard]] bool has(const Identifier& identifier) const override;
    [[nodiscard]] optional<Data> get(const Identifier& identifier) const override;
    void put(const Identifier& identifier, const Data& body) const override;
    [[nodiscard]] bool remove(const Identifier& identifier) const override;
    [[nodiscard]] uintmax_t size() const override;
    [[nodiscard]] vector<Held> held() const override;
    [[nodiscard]] Identifiers starting_with(const HashPrefix& prefix) const override;

private:
    mutable map<string, Data> m_data;
};

bool MemoryStore::has(const Identifier& identifier) const {
    return m_data.find(identifier.to_string()) != m_data.end();
}

optional<IDataSource::Data> MemoryStore::get(const Identifier& identifier) const {
    const auto found = m_data.find(identifier.to_string());

    if (found == m_data.end()) {
        return nullopt;
    }

    return found->second;
}

void MemoryStore::put(const Identifier& identifier, const Data& body) const {
    m_data[identifier.to_string()] = body;
}

bool MemoryStore::remove(const Identifier& identifier) const {
    return m_data.erase(identifier.to_string()) > 0;
}

uintmax_t MemoryStore::size() const {
    uintmax_t total = 0;

    for (const auto& [name, body] : m_data) {
        total += body.size();
    }

    return total;
}

// The handler never lists what is held.
vector<IDataSource::Held> MemoryStore::held() const {
    return {};
}

IDataSource::Identifiers
MemoryStore::starting_with([[maybe_unused]] const HashPrefix& prefix) const {
    return {};
}

// The identifier of hello, and the path that names it.
Identifier hello_id() {
    return {"sha256", string(hello_hash)};
}

string hello_path() {
    return "/data/sha256/" + string(hello_hash);
}

// hello, zlib-compressed.
string compressed_hello() {
    return Converter::text_of(Zlib::compress(Converter::bytes_of(hello), Zlib::max_level));
}

Request get(string uri) {
    return request_of("GET", std::move(uri));
}

Request put(string uri, string body) {
    return with_signature(request_of("PUT", std::move(uri), std::move(body)));
}

// Says each search is held off, and keeps the text of each identifier it is
// asked of.
DataHandler::IsHeldOff all_held_off(shared_ptr<vector<string>> asked) {
    return [asked = std::move(asked)](const Identifier& identifier) {
        asked->push_back(identifier.to_string());
        return true;
    };
}

} // namespace

// The tests read optionals after ASSERT_TRUE(x.has_value()), which this
// check does not follow.
// NOLINTBEGIN(bugprone-unchecked-optional-access)

TEST(DataHandlerTest, HeldContentIsServed) {
    const auto store = make_shared<MemoryStore>();
    const DataHandler handler(store);
    store->put(hello_id(), Converter::bytes_of(hello));

    const auto response = answer(handler, get(hello_path()));

    EXPECT_EQ(response.status_code(), 200);
    EXPECT_EQ(response.headers().get("Content-Type"), "application/octet-stream");
    EXPECT_EQ(response.body(), "hello");
}

// What an identifier names never changes, so a cache may keep it for good
// (HttpApi §20).
TEST(DataHandlerTest, HeldContentIsCacheable) {
    const auto store = make_shared<MemoryStore>();
    const DataHandler handler(store);
    store->put(hello_id(), Converter::bytes_of(hello));

    const auto response = answer(handler, get(hello_path()));

    EXPECT_EQ(response.headers().get("Cache-Control"), "public, max-age=31536000, immutable");
}

// Content stored compressed is served as it was stored (HttpApi §5.1).
TEST(DataHandlerTest, CompressedContentIsServedAsStored) {
    const auto store = make_shared<MemoryStore>();
    const DataHandler handler(store);
    store->put(hello_id(), Converter::bytes_of(compressed_hello()));

    const auto response = answer(handler, get(hello_path()));

    EXPECT_EQ(response.status_code(), 200);
    EXPECT_EQ(response.body(), compressed_hello());
}

// A hash in upper case names the same content (HttpApi §5.4), and a query
// does not change what the path names.
TEST(DataHandlerTest, UpperCaseHashAndQueryAreTaken) {
    const auto store = make_shared<MemoryStore>();
    const DataHandler handler(store);
    const auto upper_case =
        get("/data/sha256/2CF24DBA5FB0A30E26E83B2AC5B9E29E1B161E5C1FA7425E73043362938B9824");
    store->put(hello_id(), Converter::bytes_of(hello));

    EXPECT_EQ(status_of(handler, upper_case), 200);
    EXPECT_EQ(status_of(handler, get(hello_path() + "?from=test")), 200);
}

// So does an algorithm in upper case, as the Python node takes it.
TEST(DataHandlerTest, UpperCaseAlgorithmIsTaken) {
    const auto store = make_shared<MemoryStore>();
    const DataHandler handler(store);
    store->put(hello_id(), Converter::bytes_of(hello));

    EXPECT_EQ(status_of(handler, get("/data/SHA256/" + hello_id().hash())), 200);
}

// Content not held is looked for, and the client told when to ask again,
// in Retry-After and in the problem, and not to keep the answer (HttpApi
// §5.2, §17.2, §20).
TEST(DataHandlerTest, ContentNotHeldIsUnavailable) {
    const DataHandler handler(make_shared<MemoryStore>());
    Channel not_found(DataNotFound::name);

    const auto response = answer(handler, get(hello_path()));
    const auto posted = not_found.next<DataNotFound>(0ms);
    const auto problem = Json::parse(response.body());

    EXPECT_EQ(response.status_code(), 503);
    EXPECT_EQ(response.headers().get("Content-Type"), "application/problem+json");
    EXPECT_EQ(response.headers().get("Retry-After"), "5");
    EXPECT_EQ(response.headers().get("Cache-Control"), "no-store");
    EXPECT_EQ(problem.at("type").string(), "https://libranet.org/problems/content-unavailable");
    EXPECT_EQ(problem.at("status").integer(), 503);
    EXPECT_EQ(problem.at("retry_after").integer(), 5);
    ASSERT_TRUE(posted.has_value());
    EXPECT_EQ(posted->identifier.to_string(), "sha256/" + string(hello_hash));
    EXPECT_TRUE(not_found.empty());
}

// The client is told to ask again after network.retry_after_seconds.
TEST(DataHandlerTest, ContentNotHeldIsRetriedAfterTheSettingsSay) {
    const auto store = make_shared<MemoryStore>();
    const DataHandler later(store, max_decompressed_content_size, 30s);
    const DataHandler at_once(store, max_decompressed_content_size, 0s);

    const auto response = answer(later, get(hello_path()));
    const auto immediate = answer(at_once, get(hello_path()));

    EXPECT_EQ(response.status_code(), 503);
    EXPECT_EQ(response.headers().get("Retry-After"), "30");
    EXPECT_EQ(Json::parse(response.body()).at("retry_after").integer(), 30);
    EXPECT_EQ(immediate.status_code(), 503);
    EXPECT_EQ(immediate.headers().get("Retry-After"), "0");
    EXPECT_EQ(Json::parse(immediate.body()).at("retry_after").integer(), 0);
}

// Retry-After carries whole seconds, so a retry after with a fraction of
// one is rounded up, and the client never asks sooner.
TEST(DataHandlerTest, ContentNotHeldIsRetriedAfterWholeSeconds) {
    const auto store = make_shared<MemoryStore>();

    for (const auto& [retry_after, told] :
         vector<pair<DataHandler::Milliseconds, string>>{
             {1ms, "1"},
             {1'500ms, "2"},
             {2'000ms, "2"},
         }) {
        const DataHandler handler(store, max_decompressed_content_size, retry_after);

        const auto response = answer(handler, get(hello_path()));

        EXPECT_EQ(response.headers().get("Retry-After"), told) << retry_after.count() << " ms";
        EXPECT_EQ(to_string(Json::parse(response.body()).at("retry_after").integer()), told)
            << retry_after.count() << " ms";
    }
}

// While the search for content is held off, the node will not look for it,
// so it is not found (HttpApi §5.3), and not posted as needed; but it is
// posted as asked for.
TEST(DataHandlerTest, ContentHeldOffIsNotFound) {
    const auto asked = make_shared<vector<string>>();
    const DataHandler handler(make_shared<MemoryStore>(), max_decompressed_content_size,
                              DataHandler::default_retry_after_ms, all_held_off(asked));
    Channel not_found(DataNotFound::name);
    Channel requested(DataRequested::name);

    const auto response = answer(handler, get(hello_path()));

    EXPECT_EQ(response.status_code(), 404);
    EXPECT_EQ(response.headers().get("Content-Type"), "application/problem+json");
    EXPECT_FALSE(response.headers().has("Retry-After"));
    EXPECT_FALSE(response.headers().has("Cache-Control"));
    EXPECT_EQ(problem_type(response), "about:blank");
    EXPECT_EQ(*asked, vector<string>{hello_id().to_string()});
    EXPECT_TRUE(not_found.empty());
    EXPECT_TRUE(requested.next<DataRequested>(0ms).has_value());
}

// Only the search for the content asked for is held off. The function
// captures nothing, so that moving it cannot throw.
TEST(DataHandlerTest, OnlyContentHeldOffIsNotFound) {
    const auto world_id = Identifier::of(Converter::bytes_of("world"));
    const DataHandler handler(make_shared<MemoryStore>(), max_decompressed_content_size,
                              DataHandler::default_retry_after_ms,
                              [](const Identifier& identifier) {
        return identifier.hash() == hello_hash;
    });

    EXPECT_EQ(status_of(handler, get(hello_path())), 404);
    EXPECT_EQ(status_of(handler, get("/data/" + world_id.to_string())), 503);
}

// Content held is served whether or not a search for it would be held off,
// which is not asked.
TEST(DataHandlerTest, HeldContentIsServedWhileHeldOff) {
    const auto store = make_shared<MemoryStore>();
    const auto asked = make_shared<vector<string>>();
    const DataHandler handler(store, max_decompressed_content_size,
                              DataHandler::default_retry_after_ms, all_held_off(asked));
    store->put(hello_id(), Converter::bytes_of(hello));

    const auto response = answer(handler, get(hello_path()));

    EXPECT_EQ(response.status_code(), 200);
    EXPECT_EQ(response.body(), "hello");
    EXPECT_TRUE(asked->empty());
}

TEST(DataHandlerTest, NegativeRetryAfterIsRefused) {
    const auto store = make_shared<MemoryStore>();

    try {
        const DataHandler refused(store, max_decompressed_content_size, -1s);
        FAIL() << "A retry after of -1s was taken";
    } catch (const invalid_argument& error) {
        EXPECT_STREQ(error.what(), "network.retry_after_seconds must be at least 0 ms: -1000 ms");
    }
}

// Each limit on a body the Python node's storage.max_object_bytes would
// refuse is refused, as is one larger than the protocol allows.
TEST(DataHandlerTest, BodyBytesItCannotUseAreRefused) {
    const auto store = make_shared<MemoryStore>();

    for (const auto max_body_bytes : {size_t{0}, DataHandler::protocol_max_body_bytes + 1}) {
        try {
            const DataHandler refused(store, max_decompressed_content_size,
                                      DataHandler::default_retry_after_ms, nullptr, max_body_bytes);
            FAIL() << "Body bytes of " << max_body_bytes << " were taken";
        } catch (const invalid_argument& error) {
            EXPECT_EQ(string(error.what()), "storage.max_object_bytes must be from 1 to "
                                                + to_string(DataHandler::protocol_max_body_bytes)
                                                + ": " + to_string(max_body_bytes));
        }
    }
}

TEST(DataHandlerTest, HeldContentIsNotPostedAsNotFound) {
    const auto store = make_shared<MemoryStore>();
    const DataHandler handler(store);
    Channel not_found(DataNotFound::name);
    store->put(hello_id(), Converter::bytes_of(hello));

    (void)answer(handler, get(hello_path()));

    EXPECT_TRUE(not_found.empty());
}

// Each GET is posted as a request for the content, held or not, and once.
TEST(DataHandlerTest, EachGetIsPostedAsRequested) {
    const auto store = make_shared<MemoryStore>();
    const DataHandler handler(store);
    Channel requested(DataRequested::name);

    (void)answer(handler, get(hello_path()));
    store->put(hello_id(), Converter::bytes_of(hello));
    (void)answer(handler, get(hello_path()));

    const auto missing = requested.next<DataRequested>(0ms);
    const auto held = requested.next<DataRequested>(0ms);

    ASSERT_TRUE(missing.has_value());
    EXPECT_EQ(missing->identifier.to_string(), hello_id().to_string());
    ASSERT_TRUE(held.has_value());
    EXPECT_EQ(held->identifier.to_string(), hello_id().to_string());
    EXPECT_TRUE(requested.empty());
}

// Only a GET of content is a request for it: not a PUT, nor a request that
// names no content.
TEST(DataHandlerTest, OnlyAGetOfContentIsPostedAsRequested) {
    const DataHandler handler(make_shared<MemoryStore>());
    Channel requested(DataRequested::name);

    (void)answer(handler, put(hello_path(), string(hello)));
    (void)answer(handler, request_of("POST", hello_path()));
    (void)answer(handler, get("/data/sha256/x" + string(hello_hash.substr(1))));
    (void)answer(handler, get("/data/search/2cf"));

    EXPECT_TRUE(requested.empty());
}

// A hash that is not hex, or not as many digits as SHA-256's, an algorithm
// the node does not know, and ".." as one, which named the directory above
// a store (issue #782), each name no content identifier (HttpApi §5.4).
TEST(DataHandlerTest, InvalidIdentifierIsBadRequest) {
    const auto store = make_shared<MemoryStore>();
    const DataHandler handler(store);
    const auto short_hash = string(hello_hash.substr(1));
    const auto not_hex = "x" + short_hash;

    const auto response = answer(handler, get("/data/sha256/" + not_hex));

    EXPECT_EQ(response.status_code(), 400);
    EXPECT_EQ(problem_type(response), "https://libranet.org/problems/invalid-content-address");
    EXPECT_EQ(status_of(handler, get("/data/sha256/" + short_hash)), 400);
    EXPECT_EQ(status_of(handler, get(hello_path() + "0")), 400);
    EXPECT_EQ(status_of(handler, get("/data/md5/" + string(hello_hash))), 400);
    EXPECT_EQ(status_of(handler, get("/data/../" + string(hello_hash))), 400);
    EXPECT_EQ(status_of(handler, put("/data/sha256/" + not_hex, string(hello))), 400);
}

// The handler is registered for /data, so it sees whatever is beneath it:
// a path of another form, or beneath another endpoint, names no content,
// whatever the method.
TEST(DataHandlerTest, OtherPathsAreNotFound) {
    const DataHandler handler(make_shared<MemoryStore>());

    const auto response = answer(handler, get("/data"));

    EXPECT_EQ(response.status_code(), 404);
    EXPECT_EQ(problem_type(response), "about:blank");
    EXPECT_EQ(status_of(handler, get("/data/")), 404);
    EXPECT_EQ(status_of(handler, get("/data/sha256")), 404);
    EXPECT_EQ(status_of(handler, get("/data/sha256/")), 404);
    EXPECT_EQ(status_of(handler, get("/data//" + string(hello_hash))), 404);
    EXPECT_EQ(status_of(handler, get(hello_path() + "/index.html")), 404);
    EXPECT_EQ(status_of(handler, get("/data/search/2cf")), 404);
    EXPECT_EQ(status_of(handler, get("/data/karma/head")), 404);
    EXPECT_EQ(status_of(handler, get("/database")), 404);
    EXPECT_EQ(status_of(handler, request_of("POST", "/data/nodes/x")), 404);
    EXPECT_EQ(status_of(handler, request_of("POST", "/data/session")), 404);
}

// What goes on past an identifier is handed on, whatever the method, but not
// beneath another endpoint.
TEST(DataHandlerTest, PathPastTheHashIsHandedOn) {
    const DataHandler handler(make_shared<MemoryStore>(), max_decompressed_content_size,
                              DataHandler::default_retry_after_ms, nullptr,
                              DataHandler::protocol_max_body_bytes,
                              [](const Request& request, Response& response,
                                 ConnectionInfo& /*connection*/) {
        response.set_body("Read " + string(request.uri()));
    });

    EXPECT_EQ(answer(handler, get(hello_path() + "/")).body(), "Read " + hello_path() + "/");
    EXPECT_EQ(answer(handler, get("/data/md5/x/y/z?q=1")).body(), "Read /data/md5/x/y/z?q=1");
    EXPECT_EQ(answer(handler, request_of("HEAD", hello_path() + "/a")).body(),
              "Read " + hello_path() + "/a");
    EXPECT_EQ(status_of(handler, get(hello_path())), 503);
    EXPECT_EQ(status_of(handler, get("/data/sha256//a")), 404);
    EXPECT_EQ(status_of(handler, get("/data/karma/head/a")), 404);
}

TEST(DataHandlerTest, OtherMethodsAreNotAllowed) {
    const DataHandler handler(make_shared<MemoryStore>());

    const auto response = answer(handler, request_of("POST", hello_path()));

    EXPECT_EQ(response.status_code(), 405);
    EXPECT_EQ(response.headers().get("Allow"), "GET, PUT");
    EXPECT_EQ(response.headers().get("Content-Type"), "application/problem+json");
    EXPECT_EQ(status_of(handler, request_of("DELETE", hello_path())), 405);
    EXPECT_EQ(status_of(handler, request_of("HEAD", hello_path())), 405);
    EXPECT_EQ(status_of(handler, request_of("POST", "/data/md5/x")), 405);
}

TEST(DataHandlerTest, PutStoresContent) {
    const auto store = make_shared<MemoryStore>();
    const DataHandler handler(store);
    Channel stored(DataStored::name);

    const auto response = answer(handler, put(hello_path(), string(hello)));
    const auto posted = stored.next<DataStored>(0ms);

    EXPECT_EQ(response.status_code(), 201);
    EXPECT_EQ(store->get(hello_id()), Converter::bytes_of(hello));
    ASSERT_TRUE(posted.has_value());
    EXPECT_EQ(posted->identifier.to_string(), "sha256/" + string(hello_hash));
    EXPECT_FALSE(posted->node.has_value());
    EXPECT_EQ(posted->size, 5U);
    EXPECT_TRUE(stored.empty());
}

// Content sent compressed is stored as it came, under the identifier of
// what it decompresses to (HttpApi §7.1, §8).
TEST(DataHandlerTest, PutStoresCompressedContentAsReceived) {
    const auto store = make_shared<MemoryStore>();
    const DataHandler handler(store);
    Channel stored(DataStored::name);

    const auto response = answer(handler, put(hello_path(), compressed_hello()));
    const auto posted = stored.next<DataStored>(0ms);

    EXPECT_EQ(response.status_code(), 201);
    EXPECT_EQ(store->get(hello_id()), Converter::bytes_of(compressed_hello()));
    ASSERT_TRUE(posted.has_value());
    EXPECT_EQ(posted->size, compressed_hello().size());
}

// An upload must be signed (HandshakeProtocol §2.1), though the node that
// sent an earlier request on the connection is known.
TEST(DataHandlerTest, UnsignedPutIsUnauthorized) {
    const auto store = make_shared<MemoryStore>();
    const DataHandler handler(store);
    auto connection = unsigned_connection();
    connection.set_node(Identifier("sha256", string(node_hash)));

    const auto response =
        answer(handler, request_of("PUT", hello_path(), string(hello)), std::move(connection));

    EXPECT_EQ(response.status_code(), 401);
    EXPECT_EQ(problem_type(response), "https://libranet.org/problems/signature-required");
    EXPECT_FALSE(store->has(hello_id()));
}

// What is stored is named as coming from the node whose signature the
// connection carries.
TEST(DataHandlerTest, PutNamesTheNodeItCameFrom) {
    const DataHandler handler(make_shared<MemoryStore>());
    auto connection = unsigned_connection();
    Channel stored(DataStored::name);
    connection.set_node(Identifier("sha256", string(node_hash)));

    (void)answer(handler, put(hello_path(), string(hello)), std::move(connection));
    const auto posted = stored.next<DataStored>(0ms);

    ASSERT_TRUE(posted.has_value());
    ASSERT_TRUE(posted->node.has_value());
    EXPECT_EQ(posted->node->to_string(), "sha256/" + string(node_hash));
}

// Content already held is not stored again, nor posted as stored, however
// it is sent.
TEST(DataHandlerTest, PutOfContentHeldIsOk) {
    const auto store = make_shared<MemoryStore>();
    const DataHandler handler(store);
    Channel stored(DataStored::name);
    store->put(hello_id(), Converter::bytes_of(hello));

    const auto response = answer(handler, put(hello_path(), compressed_hello()));

    EXPECT_EQ(response.status_code(), 200);
    EXPECT_EQ(response.body(), "");
    EXPECT_EQ(store->get(hello_id()), Converter::bytes_of(hello));
    EXPECT_TRUE(stored.empty());
}

// Were it taken as held, the node handing it off here would delete its copy,
// and this one its own.
TEST(DataHandlerTest, PutOfContentBeingHandedOffIsUnavailable) {
    const auto store = make_shared<MemoryStore>();
    const DataHandler handler(
        store, max_decompressed_content_size, DataHandler::default_retry_after_ms, nullptr,
        DataHandler::protocol_max_body_bytes, nullptr,
        [](const Identifier& identifier) { return identifier.hash() == hello_hash; });
    const auto world_id = Identifier::of(Converter::bytes_of("world"));
    store->put(hello_id(), Converter::bytes_of(hello));

    const auto response = answer(handler, put(hello_path(), string(hello)));

    EXPECT_EQ(response.status_code(), 503);
    EXPECT_EQ(response.headers().get("Retry-After"), "5");
    EXPECT_EQ(status_of(handler, get(hello_path())), 200);
    EXPECT_EQ(status_of(handler, put("/data/" + world_id.to_string(), "world")), 201);
}

TEST(DataHandlerTest, PutOfOtherContentIsBadRequest) {
    const auto store = make_shared<MemoryStore>();
    const DataHandler handler(store);
    Channel stored(DataStored::name);
    store->put(hello_id(), Converter::bytes_of(hello));

    const auto response = answer(handler, put(hello_path(), "world"));
    const auto empty = answer(handler, put(hello_path(), ""));

    EXPECT_EQ(response.status_code(), 400);
    EXPECT_EQ(problem_type(response), "about:blank");
    EXPECT_EQ(empty.status_code(), 400);
    EXPECT_EQ(store->get(hello_id()), Converter::bytes_of(hello));
    EXPECT_TRUE(stored.empty());
}

// A body of 1 MiB is taken, and one larger is refused (HttpApi §7.1).
TEST(DataHandlerTest, PutOverOneMebibyteIsTooLarge) {
    const auto store = make_shared<MemoryStore>();
    const DataHandler handler(store);
    Channel stored(DataStored::name);
    const string largest(DataHandler::protocol_max_body_bytes, 'a');
    const auto largest_id = Identifier::of(Converter::bytes_of(largest));
    const auto too_large = largest + "a";

    const auto refused =
        answer(handler, put("/data/" + Identifier::of(Converter::bytes_of(too_large)).to_string(),
                            too_large));
    const auto taken = answer(handler, put("/data/" + largest_id.to_string(), largest));

    EXPECT_EQ(refused.status_code(), 413);
    EXPECT_EQ(problem_type(refused), "https://libranet.org/problems/content-too-large");
    EXPECT_EQ(taken.status_code(), 201);
    EXPECT_TRUE(store->has(largest_id));
    EXPECT_EQ(store->size(), DataHandler::protocol_max_body_bytes);
}

// A body larger than the handler is told to take is refused, saying how
// large one may be.
TEST(DataHandlerTest, PutOverTheBodyBytesItTakesIsTooLarge) {
    const auto store = make_shared<MemoryStore>();
    const DataHandler cramped(store, max_decompressed_content_size,
                              DataHandler::default_retry_after_ms, nullptr, hello.size() - 1);
    const DataHandler roomy(store, max_decompressed_content_size,
                            DataHandler::default_retry_after_ms, nullptr, hello.size());

    const auto refused = answer(cramped, put(hello_path(), string(hello)));

    EXPECT_EQ(refused.status_code(), 413);
    EXPECT_EQ(problem_type(refused), "https://libranet.org/problems/content-too-large");
    EXPECT_NE(refused.body().find("limited to 4 bytes; this one has 5"), string::npos)
        << refused.body();
    EXPECT_FALSE(store->has(hello_id()));
    EXPECT_EQ(status_of(roomy, put(hello_path(), string(hello))), 201);
}

// A body that would decompress to more than the handler takes is refused,
// as one that is not the content is; the limit bounds only decompressing.
TEST(DataHandlerTest, PutDecompressingPastTheLimitIsRefused) {
    const auto store = make_shared<MemoryStore>();
    const DataHandler cramped(store, hello.size() - 1);
    const DataHandler roomy(store, hello.size());

    EXPECT_EQ(status_of(cramped, put(hello_path(), compressed_hello())), 400);
    EXPECT_FALSE(store->has(hello_id()));
    EXPECT_EQ(status_of(roomy, put(hello_path(), compressed_hello())), 201);
    EXPECT_TRUE(store->remove(hello_id()));
    EXPECT_EQ(status_of(cramped, put(hello_path(), string(hello))), 201);
}

// NOLINTEND(bugprone-unchecked-optional-access)
