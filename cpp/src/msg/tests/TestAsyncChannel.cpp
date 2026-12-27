#include <gtest/gtest.h>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "msg/AsyncChannel.hpp"
#include "msg/Channel.hpp"
#include "msg/IMessage.hpp"
#include "msg/tests/Fixtures.hpp"

using fixtures::KeptLog;
using msg::AsyncChannel;
using msg::Channel;
using msg::IMessage;
using std::array;
using std::atomic;
using std::condition_variable;
using std::invalid_argument;
using std::runtime_error;
using std::scoped_lock;
using std::size_t;
using std::stoi;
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

// A callback that counts the times it is copied. Its padding makes
// it too large for std::function to hold in place, so moving the
// std::function that holds it does not copy it.
class CopyCounter {
public:
    explicit CopyCounter(int& copies) : m_copies(&copies) {}
    CopyCounter(const CopyCounter& other) : m_copies(other.m_copies), m_padding(other.m_padding) {
        ++*m_copies;
    }
    CopyCounter(CopyCounter&&) noexcept = default;
    CopyCounter& operator=(const CopyCounter&) = delete;
    CopyCounter& operator=(CopyCounter&&) = delete;
    ~CopyCounter() = default;

    void operator()(const IMessage::Ptr& /*unused*/) const {}

private:
    static constexpr size_t padding_size = 64;

    int* m_copies;
    array<char, padding_size> m_padding{};
};

} // namespace

TEST(AsyncChannelTest, ConstructionAndCallback) {
    std::mutex mutex;
    condition_variable condition;

    {
        vector<string> received;

        const AsyncChannel channel("test.async.basic", [&](const IMessage::Ptr& message) {
            {
                const scoped_lock lock(mutex);
                received.push_back(message->to_string());
            }

            condition.notify_one();
        });

        EXPECT_TRUE(channel.empty());

        constexpr auto posted_value = 42;
        Channel::post("test.async.basic", posted_value);

        unique_lock<std::mutex> lock(mutex);
        const bool delivered = condition.wait_for(lock, handling_timeout, [&] {
            return 1 == received.size();
        });
        ASSERT_TRUE(delivered);
        EXPECT_EQ(received.at(0), "42");
    }
}

TEST(AsyncChannelTest, MultipleMessagesFifoOrder) {
    std::mutex mutex;
    condition_variable condition;

    {
        vector<string> received;

        const AsyncChannel channel("test.async.fifo", [&](const IMessage::Ptr& message) {
            {
                const scoped_lock lock(mutex);
                received.push_back(message->to_string());
            }

            condition.notify_one();
        });

        constexpr auto first_value = 10;
        constexpr auto second_value = 20;
        constexpr auto third_value = 30;
        Channel::post("test.async.fifo", first_value);
        Channel::post("test.async.fifo", second_value);
        Channel::post("test.async.fifo", third_value);

        unique_lock<std::mutex> lock(mutex);
        const bool delivered = condition.wait_for(lock, handling_timeout, [&] {
            return 3 == received.size();
        });
        ASSERT_TRUE(delivered);
        EXPECT_EQ(received.at(0), "10");
        EXPECT_EQ(received.at(1), "20");
        EXPECT_EQ(received.at(2), "30");
    }
}

TEST(AsyncChannelTest, BroadcastToMultipleAsyncChannels) {
    std::mutex mutex;
    condition_variable condition;

    {
        vector<int> received_a;
        vector<int> received_b;

        const AsyncChannel channel_a("test.async.broadcast", [&](const IMessage::Ptr& message) {
            {
                const scoped_lock lock(mutex);
                received_a.push_back(stoi(message->to_string()));
            }

            condition.notify_one();
        });

        const AsyncChannel channel_b("test.async.broadcast", [&](const IMessage::Ptr& message) {
            {
                const scoped_lock lock(mutex);
                received_b.push_back(stoi(message->to_string()));
            }

            condition.notify_one();
        });

        constexpr auto posted_value = 7;
        Channel::post("test.async.broadcast", posted_value);

        unique_lock<std::mutex> lock(mutex);
        const bool delivered = condition.wait_for(lock, handling_timeout, [&] {
            return 1 == received_a.size() && 1 == received_b.size();
        });
        ASSERT_TRUE(delivered);
        EXPECT_EQ(received_a.at(0), posted_value);
        EXPECT_EQ(received_b.at(0), posted_value);
    }
}

TEST(AsyncChannelTest, CallbackExceptionLoggedAndDoesNotStopProcessing) {
    const KeptLog log;
    atomic<int> received{0};

    const AsyncChannel channel("test.async.exceptions", [&](const IMessage::Ptr& message) {
        const auto value = stoi(message->to_string());

        if (1 == value) {
            throw runtime_error("expected test exception");
        }

        received = value;
    });

    Channel::post("test.async.exceptions", 1);
    Channel::post("test.async.exceptions", 2);

    ASSERT_TRUE(wait_until([&] {
        return 2 == received.load();
    }));

    const auto lines = log.lines();

    ASSERT_EQ(lines.size(), 1U);
    EXPECT_NE(lines.at(0).find("AsyncChannel call error: expected test exception"),
              string::npos)
        << lines.at(0);
}

TEST(AsyncChannelTest, StopAndIdempotence) {
    atomic<int> callback_count{0};

    AsyncChannel channel("test.async.stop", [&](const IMessage::Ptr&) {
        ++callback_count;
    });

    Channel::post("test.async.stop", 1);
    const bool delivered = wait_until([&] {
        return 1 == callback_count.load();
    });
    EXPECT_TRUE(delivered);

    channel.stop();
    channel.stop();

    Channel::post("test.async.stop", 2);
    constexpr auto delivery_wait = 20ms;
    sleep_for(delivery_wait);
    EXPECT_EQ(callback_count.load(), 1);
}

TEST(AsyncChannelTest, DestructorStopsWorker) {
    atomic<bool> callback_called{false};

    {
        const AsyncChannel channel("test.async.destructor", [&](const IMessage::Ptr&) {
            callback_called = true;
        });
        Channel::post("test.async.destructor", 1);
        EXPECT_TRUE(wait_until([&] {
            return callback_called.load();
        }));
    }
}

TEST(AsyncChannelTest, NullCallbackRejected) {
    // cppcheck-suppress unusedScopedObject
    EXPECT_THROW(AsyncChannel("test.async.null", nullptr), invalid_argument);
}

TEST(AsyncChannelTest, CallbackMovedNotCopied) {
    int copies = 0;

    {
        const AsyncChannel channel("test.async.moved", CopyCounter(copies));
    }

    EXPECT_EQ(copies, 0);
}
