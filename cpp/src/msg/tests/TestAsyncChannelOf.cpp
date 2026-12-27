#include <gtest/gtest.h>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "msg/AsyncChannelOf.hpp"
#include "msg/Channel.hpp"
#include "msg/tests/Fixtures.hpp"

using fixtures::KeptLog;
using msg::AsyncChannelOf;
using msg::Channel;
using std::atomic;
using std::condition_variable;
using std::scoped_lock;
using std::string;
using std::unique_lock;
using std::vector;
using std::chrono::milliseconds;
using std::chrono::steady_clock;
using std::this_thread::sleep_for;
using namespace std::chrono_literals;

namespace {

// How long a test waits for its messages to be handled. A wait ends as soon
// as they are, so only a failing test waits this long; it is generous because
// a sanitizer build, sharing a slow machine with other tests, can take far
// longer than a test run alone.
constexpr auto handling_timeout = 5s;

template<typename Predicate>
bool wait_until(Predicate predicate, milliseconds timeout = handling_timeout) {
    const auto deadline = steady_clock::now() + timeout;

    while (steady_clock::now() < deadline) {
        if (predicate()) {
            return true;
        }

        sleep_for(1ms);
    }

    return predicate();
}

} // namespace

TEST(AsyncChannelOfTest, ConstructionAndCallback) {
    std::mutex mutex;
    condition_variable condition;

    {
        vector<int> received;

        const AsyncChannelOf<int> channel("test.asyncof.basic", [&](int value) {
            {
                const scoped_lock lock(mutex);
                received.push_back(value);
            }

            condition.notify_one();
        });

        EXPECT_TRUE(channel.empty());

        constexpr auto posted_value = 42;
        Channel::post("test.asyncof.basic", posted_value);

        unique_lock<std::mutex> lock(mutex);
        const bool delivered = condition.wait_for(lock, handling_timeout, [&] {
            return 1 == received.size();
        });
        ASSERT_TRUE(delivered);
        EXPECT_EQ(received.at(0), posted_value);
    }
}

TEST(AsyncChannelOfTest, MultipleMessagesFifoOrder) {
    std::mutex mutex;
    condition_variable condition;

    {
        vector<int> received;

        const AsyncChannelOf<int> channel("test.asyncof.fifo", [&](int value) {
            {
                const scoped_lock lock(mutex);
                received.push_back(value);
            }

            condition.notify_one();
        });

        constexpr auto first_value = 10;
        constexpr auto second_value = 20;
        constexpr auto third_value = 30;
        Channel::post("test.asyncof.fifo", first_value);
        Channel::post("test.asyncof.fifo", second_value);
        Channel::post("test.asyncof.fifo", third_value);

        unique_lock<std::mutex> lock(mutex);
        const bool delivered = condition.wait_for(lock, handling_timeout, [&] {
            return 3 == received.size();
        });
        ASSERT_TRUE(delivered);
        EXPECT_EQ(received.at(0), first_value);
        EXPECT_EQ(received.at(1), second_value);
        EXPECT_EQ(received.at(2), third_value);
    }
}

TEST(AsyncChannelOfTest, BroadcastToMultipleAsyncChannels) {
    std::mutex mutex;
    condition_variable condition;

    {
        vector<int> received_a;
        vector<int> received_b;

        const AsyncChannelOf<int> channel_a("test.asyncof.broadcast", [&](int value) {
            {
                const scoped_lock lock(mutex);
                received_a.push_back(value);
            }

            condition.notify_one();
        });

        const AsyncChannelOf<int> channel_b("test.asyncof.broadcast", [&](int value) {
            {
                const scoped_lock lock(mutex);
                received_b.push_back(value);
            }

            condition.notify_one();
        });

        constexpr auto posted_value = 7;
        Channel::post("test.asyncof.broadcast", posted_value);

        unique_lock<std::mutex> lock(mutex);
        const bool delivered = condition.wait_for(lock, handling_timeout, [&] {
            return 1 == received_a.size() && 1 == received_b.size();
        });
        ASSERT_TRUE(delivered);
        EXPECT_EQ(received_a.at(0), posted_value);
        EXPECT_EQ(received_b.at(0), posted_value);
    }
}

TEST(AsyncChannelOfTest, UnexpectedMessageTypeLogging) {
    const KeptLog log;
    const AsyncChannelOf<int> channel("test.asyncof.unexpected", [](int) {});

    // Post a message of unexpected type (std::string instead of int)
    Channel::post("test.asyncof.unexpected", string("mismatch"));

    ASSERT_TRUE(wait_until([&] {
        return !log.lines().empty();
    }));
    EXPECT_NE(log.lines().at(0).find("Message was of unexpected type: mismatch"),
              string::npos)
        << log.lines().at(0);
}

TEST(AsyncChannelOfTest, StopAndIdempotence) {
    atomic<int> callback_count{0};

    AsyncChannelOf<int> channel("test.asyncof.stop", [&](int) {
        ++callback_count;
    });

    Channel::post("test.asyncof.stop", 1);
    const bool delivered = wait_until([&] {
        return 1 == callback_count.load();
    });
    EXPECT_TRUE(delivered);

    channel.stop();
    channel.stop();

    Channel::post("test.asyncof.stop", 2);
    constexpr auto delivery_wait = 20ms;
    sleep_for(delivery_wait);
    EXPECT_EQ(callback_count.load(), 1);
}

TEST(AsyncChannelOfTest, DestructorStopsWorker) {
    atomic<bool> callback_called{false};

    {
        const AsyncChannelOf<int> channel("test.asyncof.destructor", [&](int) {
            callback_called = true;
        });
        Channel::post("test.asyncof.destructor", 1);
        EXPECT_TRUE(wait_until([&] {
            return callback_called.load();
        }));
    }
}
