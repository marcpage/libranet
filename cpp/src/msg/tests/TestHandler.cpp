#include <gtest/gtest.h>
#include <chrono> // IWYU pragma: keep (the ms literals)
#include <stdexcept>
#include <string>
#include <vector>

#include "logger/Logger.hpp"
#include "msg/AsyncChannel.hpp"
#include "msg/Channel.hpp"
#include "msg/Handler.hpp"
#include "msg/Timer.hpp"
#include "msg/tests/Fixtures.hpp"
#include "types/BlockingQueue.hpp"

using fixtures::KeptLog;
using logger::Logger;
using msg::AsyncChannel;
using msg::Channel;
using msg::Handler;
using msg::Timer;
using std::invalid_argument;
using std::runtime_error;
using std::string;
using std::to_string;
using std::vector;
using types::BlockingQueue;
using namespace std::chrono_literals;

namespace {

// How long a test waits for a message to be handled; only a failing test
// waits this long.
constexpr auto handling_timeout = 5s;

constexpr auto tick_name = "test.handler.tick";

struct Opened {
    static constexpr auto name = "test.handler.opened";

    // A plain struct, but for its conversion to text.
    // NOLINTNEXTLINE(misc-non-private-member-variables-in-classes)
    string door;

    explicit operator string() const { return door + " opened"; }
};

struct Closed {
    static constexpr auto name = "test.handler.closed";

    // A plain struct, but for its conversion to text.
    // NOLINTNEXTLINE(misc-non-private-member-variables-in-classes)
    string door;

    explicit operator string() const { return door + " closed"; }
};

// Keeps what its handlers are given, in the order they are given it.
class Doors {
public:
    [[nodiscard]] vector<Handler> handlers() {
        return {
            Handler::of<Opened>([this](const Opened& opened) {
            m_handled.push("opened " + opened.door);
        }),
            Handler::of<Closed>([this](const Closed& closed) {
            m_handled.push("closed " + closed.door);
        }),
            Handler::of<Timer::Tick>(tick_name, [this](const Timer::Tick& tick) {
            m_handled.push("tick " + to_string(tick.count));
        }),
        };
    }

    // What was handled next, or nothing when nothing is in time.
    [[nodiscard]] string next() {
        return m_handled.pop(handling_timeout).value_or("");
    }

private:
    BlockingQueue<string> m_handled;
};

} // namespace

TEST(HandlerTest, EachTypeGoesToItsHandlerInOrder) {
    Doors doors;
    const AsyncChannel channel(doors.handlers());

    Channel::post(Closed{"front"});
    Channel::post(tick_name, Timer::Tick{tick_name, 3});
    Channel::post(Opened{"back"});

    EXPECT_EQ(doors.next(), "closed front");
    EXPECT_EQ(doors.next(), "tick 3");
    EXPECT_EQ(doors.next(), "opened back");
}

TEST(HandlerTest, TakesItsNameFromItsType) {
    const auto handler = Handler::of<Opened>([](const Opened& /*unused*/) {});

    EXPECT_EQ(handler.name(), Opened::name);
}

TEST(HandlerTest, TakesTheNameGivenForATypeWithNone) {
    const auto handler = Handler::of<Timer::Tick>(tick_name, [](const Timer::Tick& /*unused*/) {});

    EXPECT_EQ(handler.name(), tick_name);
}

TEST(HandlerTest, LogsATypeWithNoHandlerAndGoesOn) {
    const KeptLog log;
    Logger::reset_levels(Logger::Level::Warning);
    Doors doors;
    const AsyncChannel channel(doors.handlers());

    Channel::post(Opened::name, string("not a door"));
    Channel::post(Opened{"front"});

    EXPECT_EQ(doors.next(), "opened front");

    const auto lines = log.lines();
    ASSERT_EQ(lines.size(), 1U);
    EXPECT_NE(lines.at(0).find("not a door"), string::npos) << lines.at(0);
}

TEST(HandlerTest, LogsAHandlerThatThrowsAndGoesOn) {
    const KeptLog log;
    Doors doors;
    auto handlers = doors.handlers();
    handlers.at(0) = Handler::of<Opened>([](const Opened& opened) {
        throw runtime_error("stuck " + opened.door);
    });
    const AsyncChannel channel(handlers);

    Channel::post(Opened{"front"});
    Channel::post(Closed{"back"});

    EXPECT_EQ(doors.next(), "closed back");

    const auto lines = log.lines();
    ASSERT_EQ(lines.size(), 1U);
    EXPECT_NE(lines.at(0).find("stuck front"), string::npos) << lines.at(0);
}

TEST(HandlerTest, NoFunctionIsRefused) {
    EXPECT_THROW((void)Handler::of<Opened>(nullptr), invalid_argument);
}

TEST(HandlerTest, TwoHandlersOfOneTypeAreRefused) {
    const auto ignore = [](const Timer::Tick& /*unused*/) {};
    const vector<Handler> handlers{
        Handler::of<Timer::Tick>("test.handler.first", ignore),
        Handler::of<Timer::Tick>("test.handler.second", ignore),
    };

    EXPECT_THROW(const AsyncChannel channel(handlers), invalid_argument);
}

TEST(HandlerTest, NoHandlersAreRefused) {
    const vector<Handler> none;

    EXPECT_THROW(const AsyncChannel channel(none), invalid_argument);
}
