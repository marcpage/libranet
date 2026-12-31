#include <gtest/gtest.h>
#include <string>
#include <string_view>
#include <utility>

#include "api/ClientHandler.hpp"
#include "app/OwnPages.hpp"
#include "app/Registry.hpp"
#include "http/Request.hpp"
#include "http/Response.hpp"
#include "http/ResponseCode.hpp"
#include "net/Address.hpp"
#include "storage/Identifier.hpp"
#include "types/Converter.hpp"
#include "types/Json.hpp"
#include "web/ConnectionInfo.hpp"

using api::ClientHandler;
using app::OwnPages;
using app::Registry;
using http::Request;
using http::Response;
using http::ResponseCode;
using net::Address;
using std::string;
using std::string_view;
using storage::Identifier;
using types::Converter;
using types::Json;
using web::ConnectionInfo;

namespace {

using Status = ResponseCode::Status;

constexpr string_view client_uri = "/data/client";
constexpr string_view movie_page = "http://node.example:8080/movie/";

// This machine, at its loopback address and at one on its network, and
// another machine there (RFC 5737).
constexpr string_view loopback = "127.0.0.1";
constexpr string_view own_address = "192.0.2.7";
constexpr string_view other_address = "192.0.2.8";

constexpr string_view is_local = R"({"local":true})";
constexpr string_view is_not_local = R"({"local":false})";

// Where no registry is kept, so that one there holds what it is made with.
constexpr auto no_data_dir = "/nosuch";

const Registry& registry() {
    static const auto bundle = Identifier::of(Converter::bytes_of("a bundle"));
    static const Registry applications(no_data_dir,
                                       {{"config", bundle}, {"movie", bundle}});

    return applications;
}

ConnectionInfo connection_from(string_view client) {
    constexpr Address::Port client_port = 50'000;
    constexpr Address::Port main_port = 8'080;

    return {Address(client, client_port), Address(own_address, main_port)};
}

// A request from the page referer names, or from none when it is empty.
Request request_from(const string& referer) {
    Request request;

    request.set_method("GET");
    request.set_uri(string(client_uri));
    request.headers().set("Host", "node.example:8080");

    if (!referer.empty()) {
        request.headers().set("Referer", referer);
    }

    return request;
}

// What request, from client, is answered with.
Response answer(const Request& request, string_view client = loopback) {
    const ClientHandler handler{OwnPages(registry())};
    Response response;

    handler(request, response, connection_from(client));
    return response;
}

// What one of the node's pages is answered with, asking by method for uri.
Response answer_page(string method, string uri) {
    auto request = request_from(string(movie_page));

    request.set_method(std::move(method));
    request.set_uri(std::move(uri));
    return answer(request);
}

// Whether request, from client, is answered with 403, saying what OwnPages
// says of it.
bool is_refused(const Request& request, string_view client) {
    const auto response = answer(request, client);

    return Status::Forbidden == response.code()
           && Json::parse(response.body()).at("detail").string()
                  == OwnPages(registry()).refusal(request);
}

} // namespace

TEST(ClientHandlerTest, TellsAClientOnThisMachineItIsLocal) {
    for (const auto client : {loopback, string_view("::1"), own_address}) {
        const auto response = answer(request_from(string(movie_page)), client);

        EXPECT_EQ(response.status_code(), 200) << client;
        EXPECT_EQ(response.headers().get("Content-Type", ""), "application/json") << client;
        EXPECT_EQ(response.body(), is_local) << client;
    }
}

TEST(ClientHandlerTest, TellsAClientElsewhereItIsNot) {
    const auto response = answer(request_from(string(movie_page)), other_address);

    EXPECT_EQ(response.status_code(), 200);
    EXPECT_EQ(response.headers().get("Content-Type", ""), "application/json");
    EXPECT_EQ(response.body(), is_not_local);
}

// Whatever its client, a request must come from a page of an application
// (HttpApi §2.5), as one of /config is not.
TEST(ClientHandlerTest, RefusesARequestFromNoPageOfTheNodes) {
    for (const auto* const referer :
         {"", "http://attacker.example/movie/", "http://node.example:8080/config/"}) {
        for (const auto client : {loopback, other_address}) {
            EXPECT_TRUE(is_refused(request_from(referer), client)) << referer << client;
        }
    }
}

TEST(ClientHandlerTest, AnswersWhateverTheQuery) {
    EXPECT_EQ(answer_page("GET", "/data/client?x=1").body(), is_local);
}

TEST(ClientHandlerTest, RefusesAnyOtherMethod) {
    for (const auto* const method : {"HEAD", "POST", "PUT", "DELETE"}) {
        const auto response = answer_page(method, string(client_uri));

        EXPECT_EQ(response.status_code(), 405) << method;
        EXPECT_EQ(response.headers().get("Allow", ""), "GET") << method;
    }
}

TEST(ClientHandlerTest, ServesNothingBeneathIt) {
    for (const auto* const uri : {"/data/client/", "/data/client/x"}) {
        EXPECT_EQ(answer_page("GET", uri).status_code(), 404) << uri;
    }
}
