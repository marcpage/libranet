#include <gtest/gtest.h>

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
