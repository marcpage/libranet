#include <gtest/gtest.h>
#include <string>
#include <string_view>
#include <utility>

#include "api/ApplicationsHandler.hpp"
#include "app/Registry.hpp"
#include "http/ApiPaths.hpp"
#include "http/Request.hpp"
#include "http/Response.hpp"
#include "net/Address.hpp"
#include "storage/Identifier.hpp"
#include "types/Converter.hpp"
#include "types/Json.hpp"
#include "web/ConnectionInfo.hpp"

using api::ApplicationsHandler;
using app::Registry;
using http::applications_path;
using http::Request;
using http::Response;
using net::Address;
using std::string;
using std::string_view;
using storage::Identifier;
using types::Converter;
using types::Json;
using web::ConnectionInfo;

namespace {

// The host and port the node is reached at, and its root application's page.
constexpr string_view node_host = "127.0.0.1:8080";
constexpr string_view root_page = "http://127.0.0.1:8080/";

// Where no registry is kept, so that one there holds what it is made with.
constexpr auto no_data_dir = "/nosuch";

// The bundle the tests serve name from, a different one for each.
Identifier bundle_of(string_view name) {
    return Identifier::of(Converter::bytes_of(name));
}

// A root application, /config's, and one more.
const Registry& registry() {
    static const Registry applications(no_data_dir, {
                                                        {"/", bundle_of("/")},
                                                        {"config", bundle_of("config")},
                                                        {"movie", bundle_of("movie")},
                                                    });

    return applications;
}

// What a handler listing applications answers method of uri with, on a
// connection from another machine, carrying referer unless it is empty.
Response answer(const Registry& applications, string method, string uri,
                string_view referer) {
    const ConnectionInfo connection(Address("192.0.2.1", 50'000), Address("198.51.100.1", 8'080));
    Request request;
    Response response;

    request.set_method(std::move(method));
    request.set_uri(std::move(uri));
    request.headers().set("Host", node_host);

    if (!referer.empty()) {
        request.headers().set("Referer", referer);
    }

    const ApplicationsHandler handler(applications);

    handler(request, response, connection);
    return response;
}

// What it answers a GET of the list with.
Response list_for(string_view referer) {
    return answer(registry(), "GET", string(applications_path), referer);
}

} // namespace

TEST(ApplicationsHandlerTest, ListsEachNameWithItsBundleAndThoseTrusted) {
    const Json expected = Json::Object{
        {
            "applications",
            Json::Object{
                {"/", bundle_of("/").to_string()},
                {"config", bundle_of("config").to_string()},
                {"movie", bundle_of("movie").to_string()},
            },
        },
        {"trusted", Json::Array{"/", "movie"}},
    };

    const auto response = list_for(root_page);

    EXPECT_EQ(response.status_code(), 200);
    EXPECT_EQ(response.headers().get("Content-Type", ""), "application/json");
    EXPECT_EQ(Json::parse(response.body()), expected);
}

TEST(ApplicationsHandlerTest, ListsNoneWhenNoneAreServed) {
    const auto response = answer(Registry(no_data_dir, {}), "GET", string(applications_path),
                                 "http://127.0.0.1:8080/chaos/");

    EXPECT_EQ(response.status_code(), 200);
    EXPECT_EQ(response.body(), R"({"applications":{},"trusted":[]})");
}

TEST(ApplicationsHandlerTest, AnswersAnyPageOfTheNodes) {
    for (const auto* const page : {"/", "/movie/", "/movie/index.html?q=1", "/chaos/"}) {
        EXPECT_EQ(list_for("http://" + string(node_host) + page).status_code(), 200)
            << page;
    }
}

TEST(ApplicationsHandlerTest, RefusesARequestFromNoPageOfTheNodes) {
    for (const auto* const referer :
         {"", "http://attacker.example/", "http://127.0.0.1:8080/config/"}) {
        const auto response = list_for(referer);
        const auto problem = Json::parse(response.body());

        EXPECT_EQ(response.status_code(), 403) << referer;
        EXPECT_EQ(response.headers().get("Content-Type", ""), "application/problem+json");
        EXPECT_EQ(problem.at("detail").string().rfind(
                      "This is served only to this node's own pages: ", 0),
                  0)
            << problem;
    }
}

TEST(ApplicationsHandlerTest, TakesOnlyGet) {
    for (const auto* const method : {"HEAD", "POST", "PUT", "DELETE"}) {
        const auto response =
            answer(registry(), method, string(applications_path), root_page);

        EXPECT_EQ(response.status_code(), 405) << method;
        EXPECT_EQ(response.headers().get("Allow", ""), "GET") << method;
    }
}

TEST(ApplicationsHandlerTest, ServesNoPathBeneathTheList) {
    for (const auto* const path : {"/data/applications/", "/data/applications/movie"}) {
        EXPECT_EQ(answer(registry(), "GET", path, root_page).status_code(), 404)
            << path;
    }
}
