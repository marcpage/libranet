#include <gtest/gtest.h>
#include <chrono>
#include <string>
#include <vector>

#include "types/ExpiringMap.hpp"

using std::string;
using std::vector;
using namespace std::chrono_literals;

namespace {

using ExpiringMap = types::ExpiringMap<string>;
using Keys = vector<string>;

// When each test starts.
constexpr ExpiringMap::Clock::time_point start{1h};

// How long a key is held, and half as long.
constexpr auto hold_time = 10s;
constexpr auto half_hold_time = 5s;

} // namespace

TEST(ExpiringMapTest, AKeyIsHeldUntilItsTime) {
    ExpiringMap keys;

    keys.hold("a", start, hold_time);

    EXPECT_TRUE(keys.is_held("a", start));
    EXPECT_TRUE(keys.is_held("a", start + hold_time - 1ms));
    EXPECT_FALSE(keys.is_held("a", start + hold_time));
}

TEST(ExpiringMapTest, AKeyNeverHeldIsNotHeld) {
    ExpiringMap keys;

    keys.hold("a", start, hold_time);

    EXPECT_FALSE(keys.is_held("b", start));
}

TEST(ExpiringMapTest, HoldingAKeyAgainHoldsItLonger) {
    ExpiringMap keys;

    keys.hold("a", start, hold_time);
    keys.hold("a", start + half_hold_time, hold_time);

    EXPECT_TRUE(keys.is_held("a", start + hold_time));
    EXPECT_FALSE(keys.is_held("a", start + half_hold_time + hold_time));
}

TEST(ExpiringMapTest, HoldingAKeyAgainDoesNotShortenItsHold) {
    ExpiringMap keys;

    keys.hold("a", start, hold_time);
    keys.hold("a", start + 1s, 2s);

    EXPECT_TRUE(keys.is_held("a", start + half_hold_time));
    EXPECT_FALSE(keys.is_held("a", start + hold_time));
}

TEST(ExpiringMapTest, HeldGivesOnlyTheKeysHeldNow) {
    ExpiringMap keys;

    keys.hold("c", start, hold_time);
    keys.hold("b", start, half_hold_time);
    keys.hold("a", start, hold_time);

    EXPECT_EQ(keys.held(start), (Keys{"a", "b", "c"}));
    EXPECT_EQ(keys.held(start + half_hold_time), (Keys{"a", "c"}));
    EXPECT_TRUE(keys.held(start + hold_time).empty());
}

// Asked of a time it was held at, a key is held unless it was dropped.
TEST(ExpiringMapTest, HoldingAnotherKeyDropsThoseWhoseTimeIsPast) {
    ExpiringMap keys;

    keys.hold("a", start, half_hold_time);
    keys.hold("b", start, hold_time);
    keys.hold("c", start + half_hold_time, hold_time);

    EXPECT_EQ(keys.held(start), (Keys{"b", "c"}));
}
