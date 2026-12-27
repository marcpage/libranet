#include <gtest/gtest.h>
#include <csignal>
#include <string_view>
#include <thread>

#include "node/StopSignals.hpp"

using node::StopSignals;
using std::string_view;
using std::thread;

namespace {

// Whether the thread that calls this holds signal back.
bool is_held_back(int signal) {
    sigset_t held{};

    (void)pthread_sigmask(SIG_BLOCK, nullptr, &held);
    return 1 == sigismember(&held, signal);
}

// What stop_signals says it took, once signal is sent to this thread.
string_view taken(const StopSignals& stop_signals, int signal) {
    (void)pthread_kill(pthread_self(), signal);
    return stop_signals.wait();
}

} // namespace

// One sent before it is waited for is held until it is.
TEST(StopSignalsTest, SaysWhichSignalItTook) {
    const StopSignals stop_signals;

    EXPECT_EQ(taken(stop_signals, SIGINT), "SIGINT");
    EXPECT_EQ(taken(stop_signals, SIGTERM), "SIGTERM");
}

// So that no thread the node starts is stopped by one in place of wait().
TEST(StopSignalsTest, ThreadsStartedHoldThemBack) {
    const StopSignals stop_signals;
    auto holds_interrupt = false;
    auto holds_terminate = false;

    thread([&holds_interrupt, &holds_terminate] {
        holds_interrupt = is_held_back(SIGINT);
        holds_terminate = is_held_back(SIGTERM);
    }).join();

    EXPECT_TRUE(holds_interrupt);
    EXPECT_TRUE(holds_terminate);
}

// Those held back before it was made still are.
TEST(StopSignalsTest, LetsThemThroughAgainOnceGone) {
    sigset_t interrupt{};
    sigset_t previous{};

    (void)sigemptyset(&interrupt);
    (void)sigaddset(&interrupt, SIGINT);
    (void)pthread_sigmask(SIG_BLOCK, &interrupt, &previous);

    {
        const StopSignals stop_signals;

        EXPECT_TRUE(is_held_back(SIGINT));
        EXPECT_TRUE(is_held_back(SIGTERM));
    }

    EXPECT_TRUE(is_held_back(SIGINT));
    EXPECT_FALSE(is_held_back(SIGTERM));
    (void)pthread_sigmask(SIG_SETMASK, &previous, nullptr);
}
