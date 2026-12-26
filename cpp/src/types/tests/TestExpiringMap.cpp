#include <gtest/gtest.h>
#include <chrono>
#include <string>
#include <vector>

#include "types/ExpiringMap.hpp"

using namespace std::chrono_literals;

namespace {

using ExpiringMap = types::ExpiringMap<std::string>;
using Keys = std::vector<std::string>;

// When each test starts.
constexpr ExpiringMap::Clock::time_point start{1h};

} // namespace

TEST(ExpiringMapTest, AKeyIsHeldUntilItsTime) {
    ExpiringMap keys;

    keys.hold("a", start, 10s);

    EXPECT_TRUE(keys.is_held("a", start));
    EXPECT_TRUE(keys.is_held("a", start + 10s - 1ms));
    EXPECT_FALSE(keys.is_held("a", start + 10s));
}

TEST(ExpiringMapTest, AKeyNeverHeldIsNotHeld) {
    ExpiringMap keys;

    keys.hold("a", start, 10s);

    EXPECT_FALSE(keys.is_held("b", start));
}

TEST(ExpiringMapTest, HoldingAKeyAgainHoldsItLonger) {
    ExpiringMap keys;

    keys.hold("a", start, 10s);
    keys.hold("a", start + 5s, 10s);

    EXPECT_TRUE(keys.is_held("a", start + 10s));
    EXPECT_FALSE(keys.is_held("a", start + 15s));
}

TEST(ExpiringMapTest, HoldingAKeyAgainDoesNotShortenItsHold) {
    ExpiringMap keys;

    keys.hold("a", start, 10s);
    keys.hold("a", start + 1s, 2s);

    EXPECT_TRUE(keys.is_held("a", start + 5s));
    EXPECT_FALSE(keys.is_held("a", start + 10s));
}

TEST(ExpiringMapTest, HeldGivesOnlyTheKeysHeldNow) {
    ExpiringMap keys;

    keys.hold("c", start, 10s);
    keys.hold("b", start, 5s);
    keys.hold("a", start, 10s);

    EXPECT_EQ(keys.held(start), (Keys{"a", "b", "c"}));
    EXPECT_EQ(keys.held(start + 5s), (Keys{"a", "c"}));
    EXPECT_TRUE(keys.held(start + 10s).empty());
}

// Asked of a time it was held at, a key is held unless it was dropped.
TEST(ExpiringMapTest, HoldingAnotherKeyDropsThoseWhoseTimeIsPast) {
    ExpiringMap keys;

    keys.hold("a", start, 5s);
    keys.hold("b", start, 10s);
    keys.hold("c", start + 5s, 10s);

    EXPECT_EQ(keys.held(start), (Keys{"b", "c"}));
}
