#include <gtest/gtest.h>
#include <chrono>
#include <future>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>

#include "logger/ILogOutput.hpp"
#include "logger/Logger.hpp"
#include "msg/Channel.hpp"
#include "storage/StorageFull.hpp"
#include "storage/StorageGate.hpp"

using logger::ILogOutput;
using logger::Logger;
using msg::Channel;
using std::async;
using std::future;
using std::future_status;
using std::invalid_argument;
using std::launch;
using std::make_unique;
using std::promise;
using std::runtime_error;
using std::string;
using std::string_view;
using std::chrono::steady_clock;
using storage::StorageFull;
using storage::StorageGate;
using namespace std::chrono_literals;

namespace {

// Far longer than anything here takes.
constexpr auto patience = 30s;

// How long is waited for what never comes.
constexpr auto brief = 20ms;

void post_full(bool full) {
    Channel::post(StorageFull::name, StorageFull{full});
}

// Waits for room on a thread of its own.
future<void> wait_on(StorageGate& gate) {
    return async(launch::async, [&gate] { gate.wait_for_room(); });
}

// Why gate lets a caller go without room, or nothing when there is room.
string refusal(StorageGate& gate) {
    try {
        gate.wait_for_room();
    } catch (const runtime_error& error) {
        return error.what();
    }

    return "";
}

// Tells once a caller is logged as waiting. It cannot leave before then.
class WaitingOutput : public ILogOutput {
public:
    explicit WaitingOutput(promise<void>& waiting)
        : m_waiting(&waiting) {}

    void log(string_view line) override {
        if (string_view::npos != line.find("Waiting for room")) {
            m_waiting->set_value();
        }
    }

private:
    promise<void>* m_waiting;
};

// Waits for room on a thread of its own, and returns once that waits.
future<void> wait_until_waiting(StorageGate& gate) {
    promise<void> waiting;

    Logger::remove_all_outputs();
    Logger::add_output(make_unique<WaitingOutput>(waiting));
    Logger::reset_levels(Logger::Level::Debug);

    auto done = wait_on(gate);

    waiting.get_future().wait();
    Logger::remove_all_outputs();
    Logger::reset_levels(Logger::Level::Info);
    return done;
}

} // namespace

TEST(StorageGateTest, WaitsUntilFirstToldThereIsRoom) {
    StorageGate gate;
    auto done = wait_on(gate);

    EXPECT_EQ(done.wait_for(brief), future_status::timeout);

    post_full(false);
    EXPECT_NO_THROW(done.get());
}

TEST(StorageGateTest, WaitsWhileStorageIsFull) {
    StorageGate gate;

    post_full(true);

    auto done = wait_on(gate);

    EXPECT_EQ(done.wait_for(brief), future_status::timeout);

    post_full(false);
    EXPECT_NO_THROW(done.get());
    // It is not waited for again while there is room.
    EXPECT_NO_THROW(gate.wait_for_room());
}

TEST(StorageGateTest, EachCallerWaitingIsLetGo) {
    StorageGate gate;
    auto first = wait_until_waiting(gate);
    auto second = wait_until_waiting(gate);

    post_full(false);

    EXPECT_NO_THROW(first.get());
    EXPECT_NO_THROW(second.get());
}

TEST(StorageGateTest, WaitsAgainOnceStorageIsFullAgain) {
    StorageGate gate(brief);
    const auto deadline = steady_clock::now() + patience;
    string refused;

    post_full(false);
    post_full(true);

    // Until both are heard, there may be room.
    while (refused.find("stayed full") == string::npos && steady_clock::now() < deadline) {
        refused = refusal(gate);
    }

    EXPECT_NE(refused.find("stayed full"), string::npos) << refused;
}

TEST(StorageGateTest, GivesUpOnceStorageStaysFullTooLong) {
    StorageGate gate(brief);
    const auto start = steady_clock::now();

    EXPECT_THROW(gate.wait_for_room(), runtime_error);
    EXPECT_GE(steady_clock::now() - start, brief);
}

TEST(StorageGateTest, SaysWhenItWasNeverToldWhetherStorageIsFull) {
    StorageGate gate(brief);

    EXPECT_NE(refusal(gate).find("not known"), string::npos);
}

TEST(StorageGateTest, StoppingLetsCallersGo) {
    StorageGate gate;
    auto done = wait_until_waiting(gate);

    gate.stop();

    ASSERT_EQ(done.wait_for(patience), future_status::ready);
    EXPECT_THROW(done.get(), runtime_error);
}

TEST(StorageGateTest, OnceStoppedNoCallerWaitsOrIsToldThereIsRoom) {
    StorageGate gate;

    post_full(false);
    gate.wait_for_room();
    gate.stop();

    EXPECT_NE(refusal(gate).find("stopping"), string::npos);
}

TEST(StorageGateTest, DestroyingLetsCallersGo) {
    auto gate = make_unique<StorageGate>();
    auto done = wait_until_waiting(*gate);

    gate.reset();

    ASSERT_EQ(done.wait_for(patience), future_status::ready);
    EXPECT_THROW(done.get(), runtime_error);
}

TEST(StorageGateTest, NoTimeToWaitIsRefused) {
    EXPECT_THROW((void)make_unique<StorageGate>(0ms), invalid_argument);
    EXPECT_THROW((void)make_unique<StorageGate>(-1ms), invalid_argument);
}
