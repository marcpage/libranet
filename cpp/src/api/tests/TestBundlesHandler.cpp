#include <gtest/gtest.h>
#include <cstddef>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

#include "api/BundlesHandler.hpp"
#include "app/OwnPages.hpp"
#include "app/Registry.hpp"
#include "http/Request.hpp"
#include "http/Response.hpp"
#include "net/Address.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"
#include "storage/tests/Fixtures.hpp"
#include "types/Constants.hpp"
#include "types/Converter.hpp"
#include "types/Json.hpp"
#include "web/ConnectionInfo.hpp"

using api::BundlesHandler;
using app::OwnPages;
using app::Registry;
using fixtures::MemorySource;
using fixtures::ScratchDirectory;
using http::Request;
using http::Response;
using net::Address;
using std::make_shared;
using std::shared_ptr;
using std::size_t;
using std::string;
using std::string_view;
using storage::IDataSource;
using storage::Identifier;
using testing::Test;
using types::Converter;
using types::Json;
using types::Kilobyte;
using web::ConnectionInfo;

namespace {

constexpr string_view bundles_path = "/data/bundles";

constexpr string_view invalid_request = "https://libranet.org/problems/invalid-request";
constexpr string_view unusable_bundle = "https://libranet.org/problems/unusable-bundle";
constexpr string_view no_type = "about:blank";

// A bundle as a page might write it, and as the Python node writes it and
// names it.
constexpr string_view page_bundle =
    R"({"extensions": ["sha256/cdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcd"],)"
    R"( "contents": {"é.txt": {"contents": )"
    R"(["SHA256/ABABABABABABABABABABABABABABABABABABABABABABABABABABABABABABABAB"],)"
    R"( "metadata": {"size": 5, "odd": 1}}, "old": null}, "other": 1})";
constexpr string_view stored_bundle =
    R"({"contents":{"old":null,"\u00e9.txt":{"contents":[)"
    R"("sha256/abababababababababababababababababababababababababababababababab"])"
    R"(,"metadata":{"size":5}}},"extensions":[)"
    R"("sha256/cdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcd"]})";
constexpr string_view stored_hash =
    "f1053d0cfbe9214699bbdb79452af26c852f429ebc947dd75d0151021affe90d";

// Small, so that a bundle of a few parts does not fit.
constexpr size_t max_object_bytes = 1 * Kilobyte;
constexpr size_t parts_fitting_compressed = 20;
constexpr size_t parts_fitting_nowhere = 200;

constexpr Address::Port client_port = 50'000;
constexpr Address::Port node_port = 8'080;

// On the node's machine.
ConnectionInfo local_connection() {
    return {Address("127.0.0.1", client_port), Address("127.0.0.1", node_port)};
}

ConnectionInfo remote_connection() {
    return {Address("192.0.2.1", client_port), Address("198.51.100.1", node_port)};
}

// A POST of body, said to be JSON, from the page of application.
Request post_of(string_view body, string_view application = "movie") {
    Request request;

    request.set_method("POST");
    request.set_uri(string(bundles_path));
    request.headers().set("Host", "localhost:8080");
    request.headers().set("Referer", "http://localhost:8080/" + string(application) + "/");
    request.headers().set("Content-Type", "application/json");
    request.set_body(string(body));
    return request;
}

// {"bundle": bundle}
string whole(string_view bundle) {
    return R"({"bundle": )" + string(bundle) + "}";
}

// A file bundle of this many parts, which compresses to about half, as their
// hashes are all unlike.
string file_of(size_t part_count) {
    Json::Array parts;

    for (size_t part = 0; part < part_count; ++part) {
        parts.emplace_back(Identifier::of(Converter::bytes_of(std::to_string(part))).to_string());
    }

    return Json(Json::Object{{"contents", std::move(parts)}}).to_string();
}

string member_of(const Response& response, const string& name) {
    return Json::parse(response.body()).at(name).string();
}

// Each test has an empty store, and a handler storing in it, for a node with
// movie, which is trusted, and wiki, which is not.
class BundlesHandlerTest : public Test {
protected:
    BundlesHandlerTest() {
        m_registry.add("wiki", Identifier::of(Converter::bytes_of("a bundle")));
    }

    [[nodiscard]] Response answer(const Request& request,
                                  const ConnectionInfo& connection = local_connection()) const {
        Response response;

        m_handler(request, response, connection);
        return response;
    }

    [[nodiscard]] const MemorySource& store() const noexcept {
        return *m_store;
    }

    // Expects body to be refused with 400, of type, for a reason holding
    // detail, and nothing to be stored.
    void expect_refused(string_view body, string_view type, string_view detail) const {
        const auto response = answer(post_of(body));

        ASSERT_EQ(response.status_code(), 400) << body;
        EXPECT_EQ(member_of(response, "type"), type) << body;
        EXPECT_NE(member_of(response, "detail").find(detail), string::npos) << response.body();
        EXPECT_TRUE(store().held().empty()) << body;
    }

private:
    ScratchDirectory m_directory;
    Registry m_registry{m_directory.path(),
                        {{"movie", Identifier::of(Converter::bytes_of("a bundle"))}}};
    shared_ptr<MemorySource> m_store = make_shared<MemorySource>();
    BundlesHandler m_handler{m_store, max_object_bytes, OwnPages(m_registry), {"localhost"}};
};

} // namespace

// Nothing the bundle names is held, as none of it is read.
TEST_F(BundlesHandlerTest, ABundleIsStoredAsThePythonNodeWritesIt) {
    const Identifier identifier("sha256", string(stored_hash));

    const auto response = answer(post_of(whole(page_bundle)));

    ASSERT_EQ(response.status_code(), 201) << response.body();
    EXPECT_EQ(response.headers().get("Content-Type"), "application/json");
    EXPECT_EQ(response.headers().get("Location"), "/data/" + identifier.to_string() + "/");
    EXPECT_EQ(response.body(), R"({"bundle":")" + identifier.to_string() + R"("})");

    const auto body = store().get(identifier).value_or(IDataSource::Data());

    EXPECT_EQ(identifier.content_of(body, max_object_bytes), Converter::bytes_of(stored_bundle));
    EXPECT_EQ(store().held().size(), 1U);
}

TEST_F(BundlesHandlerTest, ABundleHeldAlreadyIsNamedAgain) {
    const auto first = answer(post_of(whole(page_bundle)));
    const auto second = answer(post_of(whole(page_bundle)));

    EXPECT_EQ(second.status_code(), 201);
    EXPECT_EQ(second.body(), first.body());
    EXPECT_EQ(store().held().size(), 1U);
}

TEST_F(BundlesHandlerTest, ABundleThatFitsOnlyCompressedIsStored) {
    const auto bundle = file_of(parts_fitting_compressed);

    ASSERT_GT(bundle.size(), max_object_bytes);
    EXPECT_EQ(answer(post_of(whole(bundle))).status_code(), 201);
}

TEST_F(BundlesHandlerTest, ABundleThatFitsInNoObjectIsRefused) {
    expect_refused(whole(file_of(parts_fitting_nowhere)), no_type, "cannot be stored");
}

TEST_F(BundlesHandlerTest, ABundleThatIsNotWellFormedIsRefused) {
    expect_refused(whole(R"({"contents": {"../a": {"contents": []}}})"), unusable_bundle, "../a");
    expect_refused(whole(R"({"contents": 1})"), unusable_bundle, "");
}

// What it signs is not read, so it could not be written.
TEST_F(BundlesHandlerTest, ASignedBundleIsRefused) {
    expect_refused(whole(R"({"bundle": {"contents": {}}, "signature": "AA=="})"), unusable_bundle,
                   "signed");
}

TEST_F(BundlesHandlerTest, ABundleMustBeAnObjectGivenAlone) {
    expect_refused(R"({"bundle": {"contents": {}}, "add": {}})", invalid_request, "alone");
    expect_refused(R"({"bundle": {"contents": {}}, "base": null})", invalid_request, "alone");
    expect_refused(whole("null"), invalid_request, "object");
    expect_refused(whole(R"("{\"contents\": {}}")"), invalid_request, "object");
}

// Until Phase 6.
TEST_F(BundlesHandlerTest, AnyOtherRequestIsNotOfferedYet) {
    for (const auto* const body :
         {
             "{}",
             R"({"add": {"a.txt": {"text": "a"}}})",
             R"({"base": null, "remove": ["a"]})",
             "[]",
             "null",
         }) {
        expect_refused(body, invalid_request, "not offered yet");
    }
}

TEST_F(BundlesHandlerTest, ABodyThatIsNotJsonIsRefused) {
    expect_refused("", invalid_request, "");
    expect_refused("{", invalid_request, "");
    expect_refused("{\"bundle\": {\"contents\": \"\xff\"}}", invalid_request, "UTF-8");
}

TEST_F(BundlesHandlerTest, OnlyATrustedApplicationsPageOnThisMachineIsServed) {
    const auto body = whole(page_bundle);
    auto elsewhere = post_of(body);
    auto form = post_of(body);

    elsewhere.headers().set("Host", "node.example");
    form.headers().set("Content-Type", "text/plain");

    EXPECT_EQ(answer(post_of(body, "wiki")).status_code(), 403);
    EXPECT_EQ(answer(post_of(body), remote_connection()).status_code(), 403);
    EXPECT_EQ(answer(elsewhere).status_code(), 403);
    EXPECT_EQ(answer(form).status_code(), 415);
    EXPECT_TRUE(store().held().empty());
}

TEST_F(BundlesHandlerTest, OnlyAPostOfItsPathIsServed) {
    auto get = post_of("");
    auto beneath = post_of(whole(page_bundle));

    get.set_method("GET");
    beneath.set_uri("/data/bundles/a");

    const auto refused = answer(get);

    EXPECT_EQ(refused.status_code(), 405);
    EXPECT_EQ(refused.headers().get("Allow"), "POST");
    EXPECT_EQ(answer(beneath).status_code(), 404);
}
