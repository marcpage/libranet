#include <gtest/gtest.h>
#include <array>
#include <cstddef>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "api/StoreHandler.hpp"
#include "app/OwnPages.hpp"
#include "app/Registry.hpp"
#include "app/Store.hpp"
#include "http/Request.hpp"
#include "http/Response.hpp"
#include "io/FileReader.hpp"
#include "io/tests/Fixtures.hpp"
#include "net/Address.hpp"
#include "storage/Identifier.hpp"
#include "storage/tests/Fixtures.hpp"
#include "types/Constants.hpp"
#include "types/Converter.hpp"
#include "types/Json.hpp"
#include "web/ConnectionInfo.hpp"

using api::StoreHandler;
using app::OwnPages;
using app::Registry;
using app::Store;
using fixtures::ScratchDirectory;
using fixtures::write_file;
using http::Request;
using http::Response;
using io::FileReader;
using net::Address;
using std::array;
using std::map;
using std::size_t;
using std::string;
using std::string_view;
using std::vector;
using storage::Identifier;
using testing::Test;
using types::Converter;
using types::Json;
using types::Megabyte;
using web::ConnectionInfo;

namespace {

using Fields = map<string, string>;

constexpr size_t max_store_size = 1 * Megabyte;

// Where the movie application keeps a value, and all it keeps.
constexpr string_view last_path = "/data/store/movie/last";
constexpr string_view movie_path = "/data/store/movie";

// A value, and as the store keeps it, with its ETag, hashed as `printf
// '{"a":"x","b":[1,2]}' | shasum -a 256` does.
constexpr string_view value = R"({"b": [1, 2], "a": "x"})";
constexpr string_view value_kept = R"({"a":"x","b":[1,2]})";
constexpr string_view value_etag =
    "\"sha256-721ef82f2d6c0997bffb7a8ab3f40f8fb45b0b52ce2af3afa6b0f05efbdc317f\"";

// Pages movie's store is not served to, as Referer gives them.
constexpr array other_pages{
    "",
    "http://localhost:8080/tv/",
    "http://localhost:8080/",
    "http://localhost:8080/chaos/",
    "http://localhost:8080/config/",
    "http://attacker.example/movie/",
};

constexpr Address::Port client_port = 50'000;
constexpr Address::Port node_port = 8'080;

// Where no registry is kept, so that one there holds what it is made with.
constexpr auto no_data_dir = "/nosuch";

// The application, movie's, and two more.
const Registry& registry() {
    static const auto bundle = Identifier::of(Converter::bytes_of("a bundle"));
    static const Registry applications(
        no_data_dir, {{"/", bundle}, {"movie", bundle}, {"tv", bundle}});

    return applications;
}

// On the node's machine.
ConnectionInfo local_connection() {
    return {Address("127.0.0.1", client_port), Address("127.0.0.1", node_port)};
}

ConnectionInfo remote_connection() {
    return {Address("192.0.2.1", client_port), Address("198.51.100.1", node_port)};
}

// A request by method for uri, from movie's page, with body, if there is one,
// said to be JSON. fields are added, in place of any of its own, and one given
// empty is left out.
Request request_of(string method, string_view uri, string_view body = "",
                   const Fields& fields = {}) {
    Request request;
    Fields sent{{"Host", "localhost:8080"}, {"Referer", "http://localhost:8080/movie/"}};

    if (!body.empty()) {
        sent["Content-Type"] = "application/json";
    }

    for (const auto& [name, text] : fields) {
        sent[name] = text;
    }

    for (const auto& [name, text] : sent) {
        if (!text.empty()) {
            request.headers().set(name, text);
        }
    }

    request.set_method(std::move(method));
    request.set_uri(string(uri));
    request.set_body(string(body));
    return request;
}

string detail_of(const Response& response) {
    return Json::parse(response.body()).at("detail").string();
}

string type_of(const Response& response) {
    return Json::parse(response.body()).at("type").string();
}

// Each test has a data directory, and a handler of the stores in it, served as
// localhost.
class StoreHandlerTest : public Test {
protected:
    [[nodiscard]] Response answer(const Request& request,
                                  const ConnectionInfo& connection = local_connection()) const {
        Response response;

        m_handler(request, response, connection);
        return response;
    }

    [[nodiscard]] Response get(string_view uri) const {
        return answer(request_of("GET", uri));
    }

    [[nodiscard]] Response put(string_view uri, string_view body,
                               const Fields& fields = {}) const {
        return answer(request_of("PUT", uri, body, fields));
    }

    [[nodiscard]] Response remove(string_view uri, const Fields& fields = {}) const {
        return answer(request_of("DELETE", uri, "", fields));
    }

    // Everything movie keeps.
    [[nodiscard]] Store::Values kept() const {
        return m_store.values("movie");
    }

    [[nodiscard]] Store& store() noexcept {
        return m_store;
    }

private:
    ScratchDirectory m_directory;
    Store m_store{m_directory.path(), max_store_size};
    StoreHandler m_handler{m_store, OwnPages(registry()), {"localhost"}};
};

} // namespace

TEST_F(StoreHandlerTest, AValuePutIsReadWithItsETag) {
    const auto written = put(last_path, value);
    const auto read = get(last_path);

    // With no ETag, as the value is not kept as it was sent (HttpApi §13.3).
    EXPECT_EQ(written.status_code(), 201);
    EXPECT_EQ(written.body(), "");
    EXPECT_FALSE(written.headers().has("ETag"));
    EXPECT_EQ(read.status_code(), 200);
    EXPECT_EQ(read.headers().get("Content-Type"), "application/json");
    EXPECT_EQ(read.headers().get("Cache-Control"), "no-cache");
    EXPECT_EQ(read.headers().get("ETag"), value_etag);
    EXPECT_EQ(read.body(), value_kept);
}

TEST_F(StoreHandlerTest, PuttingAgainReplacesTheValue) {
    (void)put(last_path, value);

    const auto written = put(last_path, "null");

    EXPECT_EQ(written.status_code(), 204);
    EXPECT_EQ(written.body(), "");
    EXPECT_EQ(get(last_path).body(), "null");
}

TEST_F(StoreHandlerTest, ListsEveryValueKept) {
    EXPECT_EQ(get(movie_path).body(), R"({"values":{}})");

    (void)put(last_path, "1");
    (void)put("/data/store/movie/first", value);

    const auto listed = get(movie_path);

    EXPECT_EQ(listed.status_code(), 200);
    EXPECT_EQ(listed.headers().get("Content-Type"), "application/json");
    EXPECT_EQ(listed.headers().get("Cache-Control"), "no-cache");
    EXPECT_EQ(listed.body(), R"({"values":{"first":)" + string(value_kept) + R"(,"last":1}})");
}

TEST_F(StoreHandlerTest, AValueRemovedIsNotFound) {
    (void)put(last_path, value);

    const auto removed = remove(last_path);

    EXPECT_EQ(removed.status_code(), 204);
    EXPECT_EQ(removed.body(), "");
    EXPECT_EQ(get(last_path).status_code(), 404);
    EXPECT_EQ(remove(last_path).status_code(), 404);
    EXPECT_TRUE(kept().empty());
}

TEST_F(StoreHandlerTest, NamesArePercentDecodedAndOnlyAKeysCaseCounts) {
    EXPECT_EQ(put("/data/store/%4DOVIE/a%20b%2Fc", "1").status_code(), 201);
    EXPECT_EQ(put("/data/store/%2F/last", "2", {{"Referer", "http://localhost:8080/"}})
                  .status_code(),
              201);

    EXPECT_EQ(kept(), (Store::Values{{"a b/c", 1}}));
    EXPECT_EQ(store().values("/"), (Store::Values{{"last", 2}}));
    EXPECT_EQ(get("/data/store/movie/a%20b%2Fc").body(), "1");
    EXPECT_EQ(get("/data/store/movie/A%20b%2Fc").status_code(), 404);
}

TEST_F(StoreHandlerTest, OnlyAnApplicationsOwnPagesReadItsStore) {
    store().put({"movie", "last"}, 1);

    for (const auto* const referer : other_pages) {
        const Fields fields{{"Referer", referer}};

        EXPECT_EQ(answer(request_of("GET", movie_path, "", fields)).status_code(), 403) << referer;
        EXPECT_EQ(answer(request_of("GET", last_path, "", fields)).status_code(), 403) << referer;
    }
}

TEST_F(StoreHandlerTest, OnlyAnApplicationsOwnPagesChangeItsStore) {
    store().put({"movie", "last"}, 1);

    for (const auto* const referer : other_pages) {
        const Fields fields{{"Referer", referer}};

        EXPECT_EQ(put(last_path, "2", fields).status_code(), 403) << referer;
        EXPECT_EQ(remove(last_path, fields).status_code(), 403) << referer;
    }

    EXPECT_EQ(kept(), (Store::Values{{"last", 1}}));
}

TEST_F(StoreHandlerTest, AnyClientMayReadAndOnlyALocalOneMayChange) {
    const auto elsewhere = remote_connection();

    store().put({"movie", "last"}, 1);

    EXPECT_EQ(answer(request_of("GET", movie_path), elsewhere).status_code(), 200);
    EXPECT_EQ(answer(request_of("GET", last_path), elsewhere).status_code(), 200);

    for (const auto& request : {
             request_of("PUT", last_path, "2"),
             request_of("DELETE", last_path),
         }) {
        const auto refused = answer(request, elsewhere);

        EXPECT_EQ(refused.status_code(), 403);
        EXPECT_EQ(detail_of(refused),
                  "Changing an application's store is served only to clients on this machine.");
    }

    EXPECT_EQ(kept(), (Store::Values{{"last", 1}}));
}

// HttpApi §2.3.3, §2.4: a name another site pointed at this machine, and what
// a browser says of another site's page.
TEST_F(StoreHandlerTest, AChangeAnotherSitesPageAsksForIsRefused) {
    const vector<Fields> from_elsewhere{
        {{"Host", "attacker.example"}, {"Referer", "http://attacker.example/movie/"}},
        {{"Sec-Fetch-Site", "cross-site"}},
        {{"Sec-Fetch-Site", "same-site"}},
        {{"Origin", "http://attacker.example"}},
        {{"Origin", "null"}},
    };

    store().put({"movie", "last"}, 1);

    for (const auto& fields : from_elsewhere) {
        EXPECT_EQ(put(last_path, "2", fields).status_code(), 403) << fields.begin()->second;
        EXPECT_EQ(remove(last_path, fields).status_code(), 403) << fields.begin()->second;
    }

    EXPECT_EQ(kept(), (Store::Values{{"last", 1}}));
    EXPECT_EQ(put(last_path, "2", {{"Sec-Fetch-Site", "same-origin"}}).status_code(), 204);
    EXPECT_EQ(put(last_path, "3", {{"Origin", "http://localhost:8080"}}).status_code(), 204);
}

TEST_F(StoreHandlerTest, ABodyNotSaidToBeJsonIsRefused) {
    for (const auto* const type : {"", "text/plain", "application/jsonx", "multipart/form-data"}) {
        const Fields fields{{"Content-Type", type}};

        EXPECT_EQ(put(last_path, "1", fields).status_code(), 415) << type;
        EXPECT_EQ(answer(request_of("DELETE", last_path, "1", fields)).status_code(), 415) << type;
    }

    EXPECT_TRUE(kept().empty());
    EXPECT_EQ(put(last_path, "1", {{"Content-Type", "Application/JSON ; charset=utf-8"}})
                  .status_code(),
              201);
}

TEST_F(StoreHandlerTest, ABodyThatIsNoValueIsRefused) {
    // The store keeps a value deeper than it is sent, and Json reads none
    // nested past 128.
    constexpr size_t depth = 128;

    for (const auto& body : {
             string(),
             string("{"),
             string("1 2"),
             string("NaN"),
             string(depth, '[') + string(depth, ']'),
         }) {
        const auto refused = put(last_path, body);

        EXPECT_EQ(refused.status_code(), 400) << body;
        EXPECT_EQ(type_of(refused), "https://libranet.org/problems/invalid-request") << body;
    }

    EXPECT_TRUE(kept().empty());
}

// The answer is JSON too, so it cannot name the byte.
TEST_F(StoreHandlerTest, ABodyThatIsNotUtf8IsRefused) {
    for (const auto* const body : {"\"\xFF\"", "{\"\xFF\": 1}", "[\"\xED\xA0\x80\"]", "\xFF"}) {
        const auto refused = put(last_path, body);

        EXPECT_EQ(refused.status_code(), 400) << body;
        EXPECT_EQ(type_of(refused), "https://libranet.org/problems/invalid-request") << body;
        EXPECT_TRUE(Converter::is_utf8(refused.body())) << body;
    }

    EXPECT_TRUE(kept().empty());
}

// RFC 9110 §13.1.1. "*" is any value's only alone, and a weak tag is none's.
TEST_F(StoreHandlerTest, AChangeToAValueItsIfMatchDoesNotNameIsRefused) {
    const string tag(value_etag);

    (void)put(last_path, value);

    for (const auto& asked : {
             string("\"other\""),
             "W/" + tag,
             string("\"other\", *"),
             string(","),
         }) {
        const Fields fields{{"If-Match", asked}};

        EXPECT_EQ(put(last_path, "2", fields).status_code(), 412) << asked;
        EXPECT_EQ(remove(last_path, fields).status_code(), 412) << asked;
    }

    EXPECT_EQ(get(last_path).body(), value_kept);
    EXPECT_EQ(put("/data/store/movie/none", "1", {{"If-Match", "*"}}).status_code(), 412);
    EXPECT_EQ(remove("/data/store/movie/none", {{"If-Match", "*"}}).status_code(), 412);
}

TEST_F(StoreHandlerTest, AChangeToAValueItsIfMatchNamesIsMade) {
    const string tag(value_etag);

    for (const auto& asked : {tag, "\"other\" , " + tag, string("*"), string(" * ")}) {
        (void)put(last_path, value);

        EXPECT_EQ(put(last_path, value, {{"If-Match", asked}}).status_code(), 204) << asked;
        EXPECT_EQ(remove(last_path, {{"If-Match", asked}}).status_code(), 204) << asked;
    }
}

TEST_F(StoreHandlerTest, AStoreGrownTooLargeIsRefused) {
    const auto refused = put(last_path, "\"" + string(max_store_size, 'x') + "\"");

    EXPECT_EQ(refused.status_code(), 413);
    EXPECT_EQ(type_of(refused), "https://libranet.org/problems/content-too-large");
    EXPECT_TRUE(kept().empty());
}

// Any client may ask, so the answer does not name the file.
TEST_F(StoreHandlerTest, AStoreItCannotReadIsAnErrorAndLeftAsItIs) {
    const auto file = store().file("movie");

    write_file(file, "not a store");

    for (const auto& response : {
             get(movie_path),
             get(last_path),
             put(last_path, "1"),
             remove(last_path),
         }) {
        EXPECT_EQ(response.status_code(), 500);
        EXPECT_EQ(detail_of(response), "This application's store cannot be used.");
    }

    EXPECT_EQ(FileReader(file).read_all(), "not a store");
}

TEST_F(StoreHandlerTest, OtherPathsAreNotFound) {
    for (const auto* const path : {
             "/data/store",
             "/data/store/",
             "/data/store//last",
             "/data/store/movie/",
             "/data/store/movie/last/",
             "/data/store/movie/last/more",
             "/data/store/%FF",
             "/data/store/movie/%FF",
         }) {
        EXPECT_EQ(get(path).status_code(), 404) << path;
    }
}

// Its name is reserved, so no application has it, though its page has.
TEST_F(StoreHandlerTest, TheChaosPageHasNoStore) {
    const Fields fields{{"Referer", "http://localhost:8080/chaos/"}};

    EXPECT_EQ(answer(request_of("GET", "/data/store/chaos", "", fields)).status_code(), 404);
    EXPECT_EQ(put("/data/store/Chaos/last", "1", fields).status_code(), 404);
    EXPECT_TRUE(store().values("chaos").empty());
}

TEST_F(StoreHandlerTest, AStoreIsOnlyRead) {
    for (const auto* const method : {"HEAD", "POST", "PUT", "DELETE"}) {
        const auto refused = answer(request_of(method, movie_path));

        EXPECT_EQ(refused.status_code(), 405) << method;
        EXPECT_EQ(refused.headers().get("Allow"), "GET") << method;
    }
}

TEST_F(StoreHandlerTest, AValueIsOnlyReadKeptAndRemoved) {
    for (const auto* const method : {"HEAD", "POST", "PATCH"}) {
        const auto refused = answer(request_of(method, last_path));

        EXPECT_EQ(refused.status_code(), 405) << method;
        EXPECT_EQ(refused.headers().get("Allow"), "GET, PUT, DELETE") << method;
    }
}
