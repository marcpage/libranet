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
#include "storage/Room.hpp"
#include "storage/StorageFull.hpp"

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
using storage::Room;
using storage::StorageFull;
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
future<void> await_on(Room& room) {
    return async(launch::async, [&room] { room.await(); });
}

// Why room lets a caller go without room, or nothing when there is room.
string refusal(Room& room) {
    try {
        room.await();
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
future<void> await_until_waiting(Room& room) {
    promise<void> waiting;

    Logger::remove_all_outputs();
    Logger::add_output(make_unique<WaitingOutput>(waiting));
    Logger::reset_levels(Logger::Level::Debug);

    auto done = await_on(room);

    waiting.get_future().wait();
    Logger::remove_all_outputs();
    Logger::reset_levels(Logger::Level::Info);
    return done;
}

} // namespace

TEST(RoomTest, WaitsUntilFirstToldThereIsRoom) {
    Room room;
    auto done = await_on(room);

    EXPECT_EQ(done.wait_for(brief), future_status::timeout);

    post_full(false);
    EXPECT_NO_THROW(done.get());
}

TEST(RoomTest, WaitsWhileStorageIsFull) {
    Room room;

    post_full(true);

    auto done = await_on(room);

    EXPECT_EQ(done.wait_for(brief), future_status::timeout);

    post_full(false);
    EXPECT_NO_THROW(done.get());
    // It is not waited for again while there is room.
    EXPECT_NO_THROW(room.await());
}

TEST(RoomTest, EachCallerWaitingIsLetGo) {
    Room room;
    auto first = await_until_waiting(room);
    auto second = await_until_waiting(room);

    post_full(false);

    EXPECT_NO_THROW(first.get());
    EXPECT_NO_THROW(second.get());
}

TEST(RoomTest, WaitsAgainOnceStorageIsFullAgain) {
    Room room(brief);
    const auto deadline = steady_clock::now() + patience;
    string refused;

    post_full(false);
    post_full(true);

    // Until both are heard, there may be room.
    while (refused.find("stayed full") == string::npos && steady_clock::now() < deadline) {
        refused = refusal(room);
    }

    EXPECT_NE(refused.find("stayed full"), string::npos) << refused;
}

TEST(RoomTest, GivesUpOnceStorageStaysFullTooLong) {
    Room room(brief);
    const auto start = steady_clock::now();

    EXPECT_THROW(room.await(), runtime_error);
    EXPECT_GE(steady_clock::now() - start, brief);
}

TEST(RoomTest, SaysWhenItWasNeverToldWhetherStorageIsFull) {
    Room room(brief);

    EXPECT_NE(refusal(room).find("not known"), string::npos);
}

TEST(RoomTest, StoppingLetsCallersGo) {
    Room room;
    auto done = await_until_waiting(room);

    room.stop();

    ASSERT_EQ(done.wait_for(patience), future_status::ready);
    EXPECT_THROW(done.get(), runtime_error);
}

TEST(RoomTest, OnceStoppedNoCallerWaitsOrIsToldThereIsRoom) {
    Room room;

    post_full(false);
    room.await();
    room.stop();

    EXPECT_NE(refusal(room).find("stopping"), string::npos);
}

TEST(RoomTest, DestroyingLetsCallersGo) {
    auto room = make_unique<Room>();
    auto done = await_until_waiting(*room);

    room.reset();

    ASSERT_EQ(done.wait_for(patience), future_status::ready);
    EXPECT_THROW(done.get(), runtime_error);
}

TEST(RoomTest, NoTimeToWaitIsRefused) {
    EXPECT_THROW((void)make_unique<Room>(0ms), invalid_argument);
    EXPECT_THROW((void)make_unique<Room>(-1ms), invalid_argument);
}
