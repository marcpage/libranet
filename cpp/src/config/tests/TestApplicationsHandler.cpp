#include <gtest/gtest.h>
#include <filesystem>
#include <string>
#include <string_view>
#include <utility>

#include "app/Registry.hpp"
#include "config/ApplicationsHandler.hpp"
#include "http/Problem.hpp"
#include "http/Request.hpp"
#include "http/Response.hpp"
#include "io/tests/Fixtures.hpp"
#include "net/Address.hpp"
#include "storage/Identifier.hpp"
#include "storage/tests/Fixtures.hpp"
#include "types/Converter.hpp"
#include "types/Json.hpp"
#include "web/ConnectionInfo.hpp"

using app::Registry;
using config::ApplicationsHandler;
using fixtures::ScratchDirectory;
using fixtures::write_file;
using http::Problem;
using http::Request;
using http::Response;
using net::Address;
using std::string;
using std::string_view;
using std::filesystem::exists;
using storage::Identifier;
using testing::Test;
using types::Converter;
using types::Json;
using web::ConnectionInfo;

namespace {

constexpr string_view json = "application/json";
constexpr string_view invalid_request = "https://libranet.org/problems/invalid-request";
constexpr string_view about_blank = "about:blank";

constexpr string_view all = "/config/api/applications";
constexpr string_view movie = "/config/api/applications/movie";
constexpr string_view not_registered = "No application of this name is registered.";

// A different bundle for each content.
Identifier bundle_of(string_view content) {
    return Identifier::of(Converter::bytes_of(content));
}

// A body registering bundle as name.
string registration(string_view name, const string& bundle) {
    return Json(Json::Object{{"name", Json(name)}, {"bundle", Json(bundle)}}).to_string();
}

// The problem detail response carries, once it is known to be one.
Json problem_of(const Response& response) {
    EXPECT_EQ(response.headers().get("Content-Type", ""), Problem::content_type);
    return Json::parse(response.body());
}

string detail_of(const Response& response) {
    return problem_of(response).at("detail").string();
}

string type_of(const Response& response) {
    return problem_of(response).at("type").string();
}

// Each test has a registry holding the root application, /config's, and one
// more, those but config trusted, kept in a directory of its own.
class ConfigApplicationsTest : public Test {
protected:
    // What a request from a client on this machine is answered with.
    Response answer(string_view method, string_view target, string body = "",
                    string_view content_type = "") {
        constexpr Address::Port client_port = 50'000;
        constexpr Address::Port config_port = 8'180;
        const ConnectionInfo connection(Address("127.0.0.1", client_port),
                                        Address("127.0.0.1", config_port));
        const ApplicationsHandler handler(m_registry);
        Response response;

        handler(Request::make(method, string(target), std::move(body), content_type), response,
                connection);
        return response;
    }

    Response post(string body) {
        return answer("POST", all, std::move(body), json);
    }

    Response patch(string_view target, string body) {
        return answer("PATCH", target, std::move(body), json);
    }

    [[nodiscard]] bool is_registered(const string& name) const {
        return 1 == m_registry.applications().count(name);
    }

    // Whether an application is registered as name, and trusted.
    [[nodiscard]] bool is_trusted(const string& name) const {
        const auto applications = m_registry.applications();
        const auto named = applications.find(name);

        return applications.end() != named && named->second.is_trusted;
    }

    [[nodiscard]] bool is_changed() const {
        return exists(m_registry.file());
    }

    // Has the registry's file hold no registry.
    void spoil_file() const {
        write_file(m_registry.file(), "not a registry");
    }

    [[nodiscard]] string file_name() const {
        return m_registry.file().string();
    }

private:
    ScratchDirectory m_directory;
    Registry m_registry{m_directory.path(),
                        {
                            {"/", bundle_of("/")},
                            {"config", bundle_of("config")},
                            {"movie", bundle_of("movie")},
                        }};
};

} // namespace

TEST_F(ConfigApplicationsTest, ListsEachNameWithItsBundleAndThoseTrusted) {
    const auto response = answer("GET", all);

    ASSERT_EQ(response.status_code(), 200) << response.body();
    EXPECT_EQ(response.headers().get("Content-Type", ""), json);

    const Json expected(Json::Object{
        {
            "applications",
            Json(Json::Object{
                {"/", Json(bundle_of("/").to_string())},
                {"config", Json(bundle_of("config").to_string())},
                {"movie", Json(bundle_of("movie").to_string())},
            }),
        },
        {"trusted", Json(Json::Array{Json("/"), Json("movie")})},
    });

    EXPECT_EQ(Json::parse(response.body()), expected) << response.body();
}

TEST_F(ConfigApplicationsTest, ListsWhateverTheQuery) {
    EXPECT_EQ(answer("GET", string(all) + "?x=1").status_code(), 200);
}

TEST_F(ConfigApplicationsTest, RegistersAnApplicationUntrusted) {
    const auto bundle = bundle_of("wiki");
    const auto response = post(registration("wiki", bundle.to_string()));

    ASSERT_EQ(response.status_code(), 200) << response.body();
    EXPECT_EQ(response.headers().get("Content-Type", ""), json);
    EXPECT_EQ(Json::parse(response.body()), Json::parse(registration("wiki", bundle.to_string())));

    EXPECT_TRUE(is_registered("wiki"));
    EXPECT_FALSE(is_trusted("wiki"));
}

// However the name and the bundle were cased.
TEST_F(ConfigApplicationsTest, AnswersWithTheApplicationAsRegistered) {
    const auto bundle = bundle_of("wiki");
    const auto response =
        post(registration("WiKi", "SHA256/" + bundle.hash()));

    ASSERT_EQ(response.status_code(), 200) << response.body();
    EXPECT_EQ(Json::parse(response.body()), Json::parse(registration("wiki", bundle.to_string())));
}

TEST_F(ConfigApplicationsTest, RegisteringFromAnotherBundleEndsTrust) {
    EXPECT_EQ(post(registration("movie", bundle_of("movie").to_string())).status_code(), 200);
    EXPECT_TRUE(is_trusted("movie"));

    EXPECT_EQ(post(registration("movie", bundle_of("another").to_string())).status_code(), 200);
    EXPECT_FALSE(is_trusted("movie"));
}

TEST_F(ConfigApplicationsTest, RefusesWhatNamesNoApplication) {
    const auto bundle = bundle_of("wiki").to_string();

    for (const auto& body : {
             string(),
             string("not JSON"),
             string("[]"),
             string("{}"),
             string(R"({"name": "wiki"})"),
             R"({"bundle": ")" + bundle + R"("})",
             R"({"name": 1, "bundle": ")" + bundle + R"("})",
             string(R"({"name": "wiki", "bundle": null})"),
             registration("wiki", "sha256/abc"),
             registration("wiki", "nosuch/" + bundle_of("wiki").hash()),
             registration("", bundle),
             registration("a/b", bundle),
             registration("..", bundle),
             registration("data", bundle),
             registration("\xFF", bundle),
         }) {
        const auto response = post(body);

        EXPECT_EQ(response.status_code(), 400) << body << response.body();
        EXPECT_EQ(type_of(response), invalid_request) << body;
        EXPECT_FALSE(detail_of(response).empty()) << body;
    }

    EXPECT_FALSE(is_changed());
}

TEST_F(ConfigApplicationsTest, RefusalSaysWhy) {
    EXPECT_EQ(detail_of(post(R"({"name": "wiki"})")),
              "An application must be a JSON object whose \"name\" and \"bundle\" are strings");
    EXPECT_EQ(detail_of(post(registration("data", bundle_of("wiki").to_string()))),
              "An application must not have a reserved name: data");
}

TEST_F(ConfigApplicationsTest, TrustsAnApplicationOrNot) {
    const auto untrusted = patch(movie, R"({"trusted": false})");

    EXPECT_EQ(untrusted.status_code(), 204) << untrusted.body();
    EXPECT_TRUE(untrusted.body().empty());
    EXPECT_FALSE(is_trusted("movie"));

    EXPECT_EQ(patch(movie, R"({"trusted": true})").status_code(), 204);
    EXPECT_TRUE(is_trusted("movie"));
}

TEST_F(ConfigApplicationsTest, RefusesTrustThatIsNeitherTrueNorFalse) {
    for (const auto* const body :
         {"", "not JSON", "true", "{}", R"({"trusted": "false"})", R"({"trusted": 0})"}) {
        const auto response = patch(movie, body);

        EXPECT_EQ(response.status_code(), 400) << body << response.body();
        EXPECT_EQ(type_of(response), invalid_request) << body;
    }

    EXPECT_FALSE(is_changed());
}

TEST_F(ConfigApplicationsTest, RefusesToTrustConfigOrNot) {
    const auto response =
        patch("/config/api/applications/config", R"({"trusted": true})");

    EXPECT_EQ(response.status_code(), 400) << response.body();
    EXPECT_EQ(detail_of(response),
              "The /config application can be neither trusted nor untrusted");
    EXPECT_FALSE(is_changed());
}

TEST_F(ConfigApplicationsTest, RemovesAnApplication) {
    const auto response = answer("DELETE", movie);

    EXPECT_EQ(response.status_code(), 204) << response.body();
    EXPECT_TRUE(response.body().empty());
    EXPECT_FALSE(is_registered("movie"));
    EXPECT_TRUE(is_registered("/"));
}

TEST_F(ConfigApplicationsTest, NameIsPercentDecodedWhateverItsCase) {
    EXPECT_EQ(patch("/config/api/applications/%2F", R"({"trusted": false})").status_code(), 204);
    EXPECT_FALSE(is_trusted("/"));
    EXPECT_EQ(answer("DELETE", "/config/api/applications/%2f").status_code(), 204);
    EXPECT_FALSE(is_registered("/"));
    EXPECT_EQ(answer("DELETE", "/config/api/applications/MO%56IE?x=1").status_code(), 204);
    EXPECT_FALSE(is_registered("movie"));
}

// Only a query writes a space as a plus.
TEST_F(ConfigApplicationsTest, PlusInANameIsAPlus) {
    EXPECT_EQ(post(registration("a+b", bundle_of("a+b").to_string())).status_code(), 200);
    EXPECT_EQ(answer("DELETE", "/config/api/applications/a+b").status_code(), 204);
    EXPECT_FALSE(is_registered("a+b"));
}

TEST_F(ConfigApplicationsTest, ANameNotRegisteredIsNotFound) {
    for (const auto* const target :
         {"/config/api/applications/wiki", "/config/api/applications/%FF"}) {
        for (const auto& response :
             {patch(target, R"({"trusted": true})"), answer("DELETE", target)}) {
            EXPECT_EQ(response.status_code(), 404) << target << response.body();
            EXPECT_EQ(detail_of(response), not_registered) << target;
        }
    }

    EXPECT_FALSE(is_changed());
}

// A page on another site can send a form's types without asking the node
// first (HttpApi §2.3.3), so none of them is read.
TEST_F(ConfigApplicationsTest, BodyNotSaidToBeJsonIsRefusedUnread) {
    const auto body = registration("wiki", bundle_of("wiki").to_string());

    for (const auto* const content_type : {"", "text/plain", "application/jsonx"}) {
        const auto posted = answer("POST", all, body, content_type);
        const auto patched = answer("PATCH", movie, R"({"trusted": false})", content_type);

        EXPECT_EQ(posted.status_code(), 415) << content_type << posted.body();
        EXPECT_EQ(type_of(posted), about_blank) << content_type;
        EXPECT_EQ(patched.status_code(), 415) << content_type << patched.body();
    }

    EXPECT_FALSE(is_changed());
}

TEST_F(ConfigApplicationsTest, RefusesAnyOtherMethodOfTheList) {
    for (const auto* const method : {"PUT", "PATCH", "DELETE", "HEAD"}) {
        const auto response = answer(method, all);

        EXPECT_EQ(response.status_code(), 405) << method << response.body();
        EXPECT_EQ(response.headers().get("Allow", ""), "GET, POST") << method;
    }

    EXPECT_FALSE(is_changed());
}

TEST_F(ConfigApplicationsTest, RefusesAnyOtherMethodOfAnApplication) {
    for (const auto* const method : {"GET", "POST", "PUT", "HEAD"}) {
        const auto response = answer(method, movie);

        EXPECT_EQ(response.status_code(), 405) << method << response.body();
        EXPECT_EQ(response.headers().get("Allow", ""), "PATCH, DELETE") << method;
    }

    EXPECT_FALSE(is_changed());
}

TEST_F(ConfigApplicationsTest, ServesNothingBeneathAnApplicationNorAtNoName) {
    for (const auto* const target : {
             "/config/api/applications/",
             "/config/api/applications/movie/",
             "/config/api/applications/movie/x",
             "/config/api/applicationsx",
         }) {
        const auto response = answer("DELETE", target);

        EXPECT_EQ(response.status_code(), 404) << target << response.body();
        EXPECT_EQ(detail_of(response), "No resource exists at this path.") << target;
    }
}

// Only a client on this machine asks, and it is the file to mend.
TEST_F(ConfigApplicationsTest, ARegistryThatCannotBeReadIsAnErrorNamingItsFile) {
    spoil_file();

    for (const auto& response : {
             answer("GET", all),
             post(registration("wiki", bundle_of("wiki").to_string())),
             patch(movie, R"({"trusted": false})"),
             answer("DELETE", movie),
         }) {
        EXPECT_EQ(response.status_code(), 500) << response.body();
        EXPECT_NE(detail_of(response).find(file_name()), string::npos) << response.body();
    }
}
