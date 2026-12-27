#include <gtest/gtest.h>
#include <string>
#include <thread>

#include "api/ServedBody.hpp"
#include "http/Response.hpp"

using api::ServedBody;
using http::Response;
using std::string;
using std::thread;

namespace {

// What body is answered with.
Response answer(const ServedBody& body) {
    Response response;

    body.answer(response);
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
