#include <gtest/gtest.h>
#include <algorithm>
#include <chrono>
#include <future>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "logger/Logger.hpp"
#include "msg/Channel.hpp"
#include "storage/Arrivals.hpp"
#include "storage/DataStored.hpp"
#include "storage/Identifier.hpp"
#include "storage/tests/Fixtures.hpp"

using fixtures::hello_hash;
using fixtures::KeepingOutput;
using logger::Logger;
using msg::Channel;
using std::any_of;
using std::async;
using std::future;
using std::future_status;
using std::launch;
using std::make_shared;
using std::make_unique;
using std::nullopt;
using std::promise;
using std::runtime_error;
using std::string;
using std::string_view;
using std::vector;
using storage::Arrivals;
using storage::DataStored;
using storage::Identifier;
using namespace std::chrono_literals;

namespace {

using Clock = Arrivals::Clock;

// Far longer than anything here takes.
constexpr auto patience = 30s;

// How long a request waits for what never comes.
constexpr auto brief = 20ms;

// The SHA-256 of "abc" (FIPS 180-2 B.1).
constexpr auto abc_hash = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";

Identifier hello() {
    return {"sha256", hello_hash};
}

Identifier abc() {
    return {"sha256", abc_hash};
}

// What is posted once identifier's content is stored.
void post_stored(const Identifier& identifier) {
    Channel::post(DataStored::name, DataStored{identifier, nullopt, 1});
}

// Whether identifier's content arrives, waited for from a thread of its own.
// waiting is told once no arrival can be missed.
future<bool> await_on(Arrivals& arrivals, const Identifier& identifier, promise<void>& waiting) {
    return async(launch::async, [&arrivals, awaited = identifier, &waiting] {
        return arrivals.await(awaited, Clock::now() + patience, [&waiting] {
            waiting.set_value();
            return false;
        });
    });
}

// Whether one of lines holds text.
bool logged(const vector<string>& lines, string_view text) {
    return any_of(lines.begin(), lines.end(), [text](const string& line) {
        return string::npos != line.find(text);
    });
}

} // namespace

TEST(ArrivalsTest, WhatIsHereIsNotWaitedFor) {
    Arrivals arrivals;
    const auto start = Clock::now();

    EXPECT_TRUE(arrivals.await(hello(), start + patience, [] { return true; }));
    EXPECT_LT(Clock::now() - start, patience);
}

// As content may be stored just after the store was found to lack it.
TEST(ArrivalsTest, WhatIsStoredAsItIsLookedForIsNotMissed) {
    Arrivals arrivals;

    EXPECT_TRUE(arrivals.await(hello(), Clock::now() + patience, [] {
        post_stored(hello());
        return false;
    }));
}

TEST(ArrivalsTest, EachRequestWaitingForItIsWoken) {
    Arrivals arrivals;
    promise<void> first_waiting;
    promise<void> second_waiting;
    auto first = await_on(arrivals, hello(), first_waiting);
    auto second = await_on(arrivals, hello(), second_waiting);

    first_waiting.get_future().wait();
    second_waiting.get_future().wait();
    post_stored(hello());

    EXPECT_TRUE(first.get());
    EXPECT_TRUE(second.get());
}

TEST(ArrivalsTest, OtherContentWakesNoRequest) {
    Arrivals arrivals;
    promise<void> waiting;
    auto arrived = await_on(arrivals, hello(), waiting);

    waiting.get_future().wait();
    post_stored(abc());
    EXPECT_EQ(arrived.wait_for(brief), future_status::timeout);

    post_stored(hello());
    EXPECT_TRUE(arrived.get());
}

TEST(ArrivalsTest, WaitsNoLongerThanTheDeadline) {
    Arrivals arrivals;
    const auto deadline = Clock::now() + brief;

    EXPECT_FALSE(arrivals.await(hello(), deadline, [] { return false; }));
    EXPECT_GE(Clock::now(), deadline);
}

TEST(ArrivalsTest, DeadlinePastIsNotWaitedFor) {
    Arrivals arrivals;

    EXPECT_FALSE(arrivals.await(hello(), Clock::now() - brief, [] { return false; }));
}

// As a request asks again for what it still lacks.
TEST(ArrivalsTest, RequestMayWaitAgain) {
    Arrivals arrivals;

    EXPECT_FALSE(arrivals.await(hello(), Clock::now() + brief, [] { return false; }));
    EXPECT_TRUE(arrivals.await(hello(), Clock::now() + patience, [] {
        post_stored(hello());
        return false;
    }));
    // An arrival is told only to the requests waiting as it comes.
    EXPECT_FALSE(arrivals.await(hello(), Clock::now() + brief, [] { return false; }));
}

TEST(ArrivalsTest, StoppingLetsRequestsGo) {
    Arrivals arrivals;
    promise<void> waiting;
    auto arrived = await_on(arrivals, hello(), waiting);
    const auto start = Clock::now();

    waiting.get_future().wait();
    arrivals.stop();

    EXPECT_FALSE(arrived.get());
    EXPECT_FALSE(arrivals.await(hello(), start + patience, [] { return false; }));
    EXPECT_LT(Clock::now() - start, patience);
}

TEST(ArrivalsTest, DestroyingLetsRequestsGo) {
    auto arrivals = make_unique<Arrivals>();
    promise<void> waiting;
    auto arrived = await_on(*arrivals, hello(), waiting);

    waiting.get_future().wait();
    arrivals.reset();

    // The destructor waited for the request to leave, but not for its thread.
    ASSERT_EQ(arrived.wait_for(patience / 2), future_status::ready);
    EXPECT_FALSE(arrived.get());
}

// Were the request not forgotten, the destructor would wait for it.
TEST(ArrivalsTest, FailingToLookIsThrownAndForgotten) {
    Arrivals arrivals;

    EXPECT_THROW((void)arrivals.await(hello(), Clock::now() + patience,
                                      []() -> bool { throw runtime_error("could not look"); }),
                 runtime_error);
}

TEST(ArrivalsTest, MessageOfAnotherTypeIsLogged) {
    const auto lines = make_shared<vector<string>>();

    Logger::remove_all_outputs();
    Logger::add_output(make_unique<KeepingOutput>(lines));
    Logger::reset_levels(Logger::Level::Error);

    {
        Arrivals arrivals;

        Channel::post(DataStored::name, string("not content"));
        // Handled after it, so once this is, it has been.
        EXPECT_TRUE(arrivals.await(hello(), Clock::now() + patience, [] {
            post_stored(hello());
            return false;
        }));
    }

    Logger::remove_all_outputs();
    EXPECT_TRUE(logged(*lines, "not content"));
}
