#include <gtest/gtest.h>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

#include "logger/ILogOutput.hpp"
#include "logger/Logger.hpp"
#include "types/Turns.hpp"

using logger::ILogOutput;
using logger::Logger;
using std::async;
using std::future;
using std::future_status;
using std::launch;
using std::make_unique;
using std::mutex;
using std::optional;
using std::promise;
using std::scoped_lock;
using std::string_view;
using std::vector;
using types::Turns;
using namespace std::chrono_literals;

namespace {

// Far longer than anything here takes.
constexpr auto patience = 30s;

// How long is waited for what never comes.
constexpr auto brief = 20ms;

// Tells once a caller is logged as waiting. Its place is taken by then.
class WaitingOutput : public ILogOutput {
public:
    explicit WaitingOutput(promise<void>& waiting)
        : m_waiting(&waiting) {}

    void log(string_view line) override {
        if (string_view::npos != line.find("Waiting for a turn")) {
            m_waiting->set_value();
        }
    }

private:
    promise<void>* m_waiting;
};

// Calls caller on a thread of its own, and returns once it waits for a turn.
template<typename Caller>
future<bool> start_waiting(Caller caller) {
    promise<void> waiting;

    Logger::remove_all_outputs();
    Logger::add_output(make_unique<WaitingOutput>(waiting));
    Logger::reset_levels(Logger::Level::Debug);

    auto done = async(launch::async, std::move(caller));

    EXPECT_EQ(waiting.get_future().wait_for(patience), future_status::ready);
    Logger::remove_all_outputs();
    Logger::reset_levels(Logger::Level::Info);
    return done;
}

// Whether a caller that had to wait was given a turn, which it ends at once.
future<bool> start_waiting_for(Turns& turns) {
    return start_waiting([&turns] { return turns.wait_for_turn().has_value(); });
}

} // namespace

TEST(TurnsTest, ACallerGoesAtOnceWhenNoOtherHoldsATurn) {
    Turns turns;

    EXPECT_TRUE(turns.wait_for_turn().has_value());
    // The first turn has ended, so this does not wait for it.
    EXPECT_TRUE(turns.wait_for_turn().has_value());
}

TEST(TurnsTest, ACallerWaitsUntilTheTurnHeldEnds) {
    Turns turns;
    auto held = turns.wait_for_turn();
    auto waiting = start_waiting_for(turns);

    EXPECT_EQ(waiting.wait_for(brief), future_status::timeout);

    held.reset();
    EXPECT_TRUE(waiting.get());
}

TEST(TurnsTest, ATurnThatIsMovedEndsOnce) {
    Turns turns;
    auto held = turns.wait_for_turn();
    optional<Turns::Turn> moved(std::move(held));
    auto waiting = start_waiting_for(turns);

    held.reset();
    EXPECT_EQ(waiting.wait_for(brief), future_status::timeout);

    moved.reset();
    EXPECT_TRUE(waiting.get());
}

TEST(TurnsTest, CallersGoInTheOrderTheyAsked) {
    constexpr int callers = 8;
    Turns turns;
    mutex order_mutex;
    vector<int> order;
    vector<int> expected;
    vector<future<bool>> waiting;
    auto held = turns.wait_for_turn();

    for (int caller = 0; caller < callers; ++caller) {
        expected.push_back(caller);
        waiting.push_back(start_waiting([&turns, &order_mutex, &order, caller] {
            const auto turn = turns.wait_for_turn();
            const scoped_lock lock(order_mutex);

            order.push_back(caller);
            return turn.has_value();
        }));
    }

    held.reset();

    for (auto& caller : waiting) {
        EXPECT_TRUE(caller.get());
    }

    EXPECT_EQ(order, expected);
}

TEST(TurnsTest, StoppingLetsEachCallerGoWithoutATurn) {
    Turns turns;
    const auto held = turns.wait_for_turn();
    auto first = start_waiting_for(turns);
    auto second = start_waiting_for(turns);

    // The turn held has not ended, and is not waited for.
    turns.stop();

    EXPECT_FALSE(first.get());
    EXPECT_FALSE(second.get());
}

TEST(TurnsTest, OnceStoppedEachCallerIsRefused) {
    Turns turns;

    turns.stop();

    EXPECT_FALSE(turns.wait_for_turn().has_value());
}

TEST(TurnsTest, EndingATurnOnceStoppedGivesNoOtherCallerOne) {
    Turns turns;
    auto held = turns.wait_for_turn();

    turns.stop();
    held.reset();

    EXPECT_FALSE(turns.wait_for_turn().has_value());
}

TEST(TurnsTest, DestroyingLetsCallersGoAndWaitsForTheTurnHeld) {
    auto turns = make_unique<Turns>();
    auto held = turns->wait_for_turn();
    auto waiting = start_waiting_for(*turns);
    const auto destroyed = async(launch::async, [&turns] { turns.reset(); });

    EXPECT_FALSE(waiting.get());
    EXPECT_EQ(destroyed.wait_for(brief), future_status::timeout);

    held.reset();
    EXPECT_EQ(destroyed.wait_for(patience), future_status::ready);
}
