#include <gtest/gtest.h>
#include <functional>
#include <string>
#include <thread>

#include "api/ServedBody.hpp"
#include "http/Request.hpp"
#include "http/Response.hpp"

using api::ServedBody;
using http::Request;
using http::Response;
using std::function;
using std::string;
using std::thread;

namespace {

// What body is answered with.
Response answer(const ServedBody& body) {
    Response response;

    body.answer(response);
    return response;
}

// What body, served at /list, answers method at target with. take_posted is
// called for what is posted.
Response served(
    const ServedBody& body, const string& method, const string& target,
    const function<void()>& take_posted = [] { ADD_FAILURE() << "nothing was posted"; }) {
    Response response;

    body.serve("/list", Request::make(method, target), response, take_posted);
    return response;
}

} // namespace

TEST(ServedBodyTest, TextIsAnsweredAsJson) {
    const ServedBody body(R"({"nodes":{}})");

    const auto response = answer(body);

    EXPECT_EQ(response.status_code(), 200);
    EXPECT_EQ(response.headers().get("Content-Type"), "application/json");
    EXPECT_EQ(response.body(), R"({"nodes":{}})");
}

TEST(ServedBodyTest, TextSetReplacesTheOneBefore) {
    ServedBody body("[1]");

    body.set_text("[2]");

    EXPECT_EQ(answer(body).body(), "[2]");
    EXPECT_EQ(answer(body).body(), "[2]");
}

TEST(ServedBodyTest, ServesAGetAtItsPathAlone) {
    const ServedBody body("[1]");

    EXPECT_EQ(served(body, "GET", "/list?a=b").body(), "[1]");
    EXPECT_EQ(served(body, "GET", "/lists").status_code(), 404);
}

TEST(ServedBodyTest, HandsOverAPostAtItsPathAlone) {
    const ServedBody body("[1]");
    auto posts = 0;
    const auto take_posted = [&posts] { ++posts; };

    EXPECT_EQ(served(body, "POST", "/lists", take_posted).status_code(), 404);
    EXPECT_EQ(posts, 0);
    EXPECT_EQ(served(body, "POST", "/list", take_posted).body(), "");
    EXPECT_EQ(posts, 1);
}

TEST(ServedBodyTest, RefusesAnotherMethod) {
    const auto refused = served(ServedBody("[1]"), "PUT", "/list");

    EXPECT_EQ(refused.status_code(), 405);
    EXPECT_EQ(refused.headers().get("Allow"), "GET, POST");
}

// Text set while it is answered with is answered whole, or the one before it.
TEST(ServedBodyTest, TextIsSetWhileAnswered) {
    constexpr auto rounds = 1'000;
    constexpr auto length = 1'000;
    const string ones(length, '1');
    const string twos(length, '2');
    ServedBody body(ones);
    thread setter([&] {
        for (auto round = 0; round < rounds; ++round) {
            body.set_text(0 == round % 2 ? twos : ones);
        }
    });

    for (auto round = 0; round < rounds; ++round) {
        const auto response = answer(body);

        EXPECT_TRUE(ones == response.body() || twos == response.body());
    }

    setter.join();
}
