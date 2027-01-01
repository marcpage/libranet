#include <gtest/gtest.h>
#include <stdexcept>

#include "http/Problem.hpp"
#include "http/Request.hpp"
#include "http/Response.hpp"
#include "http/ResponseCode.hpp"
#include "net/Address.hpp"
#include "types/Json.hpp"
#include "web/ConnectionInfo.hpp"
#include "web/Refusals.hpp"

using http::Problem;
using http::Request;
using http::Response;
using http::ResponseCode;
using net::Address;
using std::invalid_argument;
using types::Json;
using web::ConnectionInfo;
using web::Refusals;

namespace {

constexpr Address::Port remote_port = 50'000;
constexpr Address::Port local_port = 8'080;

// A connection from an address set aside for documentation (RFC 5737).
ConnectionInfo connection() {
    return {Address("192.0.2.1", remote_port), Address("198.51.100.1", local_port)};
}

} // namespace

TEST(RefusalsTest, DescriptionNamesTheRequestAndWhoSentIt) {
    EXPECT_EQ(Refusals::description_of(Request::make("GET", "/data/client?a=b"), connection()),
              "GET /data/client?a=b from 192.0.2.1:50000:");
}

TEST(RefusalsTest, AnswerIsTheProblem) {
    Response response;

    Refusals::answer(Problem(ResponseCode::Status::Forbidden, "Not for you."),
                     Request::make("GET", "/data/client"), connection(), response);

    EXPECT_EQ(response.status_code(), 403);
    EXPECT_EQ(Json::parse(response.body()).at("detail").string(), "Not for you.");
}

TEST(RefusalsTest, InvalidRequestIsAnsweredWithWhatIsWrongWithIt) {
    Response response;

    Refusals::answer_invalid(Problem::Type::InvalidRequest, invalid_argument("No such thing"),
                             Request::make("POST", "/"), connection(), response);

    const auto problem = Json::parse(response.body());

    EXPECT_EQ(response.status_code(), 400);
    EXPECT_EQ(problem.at("type").string(), "https://libranet.org/problems/invalid-request");
    EXPECT_EQ(problem.at("detail").string(), "No such thing");
}

TEST(RefusalsTest, JsonIsAcceptedUnanswered) {
    Response response;

    EXPECT_TRUE(Refusals::accept_json_or_answer(
        Request::make("POST", "/", "{}", "application/json; charset=utf-8"), connection(),
        response));
    EXPECT_EQ(response.status_code(), 200);
    EXPECT_EQ(response.body(), "");
}

TEST(RefusalsTest, ABodyNotSaidToBeJsonIsRefusedSayingWhy) {
    Response named;
    Response unnamed;

    EXPECT_FALSE(Refusals::accept_json_or_answer(Request::make("POST", "/", "{}", "text/plain"),
                                                 connection(), named));
    EXPECT_EQ(named.status_code(), 415);
    EXPECT_EQ(Json::parse(named.body()).at("detail").string(),
              "A request body's Content-Type must be application/json, not text/plain");

    EXPECT_FALSE(Refusals::accept_json_or_answer(Request::make("POST", "/", "{}"), connection(),
                                                 unnamed));
    EXPECT_EQ(unnamed.status_code(), 415);
    EXPECT_EQ(Json::parse(unnamed.body()).at("detail").string(),
              "A request body's Content-Type must be application/json, and this request names "
              "none");
}
