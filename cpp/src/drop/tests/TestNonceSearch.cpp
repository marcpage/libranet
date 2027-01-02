#include <gtest/gtest.h>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <future>
#include <stdexcept>
#include <string>

#include "crypto/IHasher.hpp"
#include "drop/NonceSearch.hpp"
#include "drop/Target.hpp"
#include "types/Converter.hpp"

using crypto::IHasher;
using drop::NonceSearch;
using drop::Target;
using std::async;
using std::future_status;
using std::invalid_argument;
using std::launch;
using std::size_t;
using std::string;
using std::to_string;
using std::uint64_t;
using std::chrono::steady_clock;
using types::Converter;

namespace {

using Milliseconds = NonceSearch::Milliseconds;

constexpr Milliseconds no_time_ms{0};
// As many bits as a hash has, which no search finds.
constexpr size_t every_bit = 256;

Target alice() {
    return Target::of("user:alice");
}

// A drop's content, and the null byte after it. With no nonce, its hash shares
// no bits with alice's.
NonceSearch::Bytes prefix() {
    return Converter::bytes_of(string("hi") + '\0');
}

Target::Hash hash_with(const string& nonce) {
    const auto hasher = IHasher::Sha256();

    hasher->update(prefix());
    hasher->update(nonce);
    return hasher->digest();
}

// What a search finds, or "stopped", which is no nonce a search tries.
string found(Milliseconds search_ms, size_t min_bits) {
    return NonceSearch().find(alice(), prefix(), search_ms, min_bits).value_or("stopped");
}

} // namespace

TEST(NonceSearchTest, NoTimeAndNoBitsGiveTheEmptyNonce) {
    EXPECT_EQ(found(no_time_ms, 0), "");
}

TEST(NonceSearchTest, GoesOnPastItsTimeUntilItHasTheBits) {
    constexpr size_t min_bits = 12;

    EXPECT_GE(alice().matching_bits(hash_with(found(no_time_ms, min_bits))), min_bits);
}

TEST(NonceSearchTest, NonceIsACountInDecimal) {
    const auto nonce = found(no_time_ms, 1);

    EXPECT_EQ(to_string(Converter::parse_decimal<uint64_t>(nonce)), nonce);
}

// However soon it has the bits, a search tries the first few thousand counts
// once it tries any.
TEST(NonceSearchTest, GivesTheNearestItTried) {
    constexpr uint64_t surely_tried = 1000;
    const auto target = alice();
    const auto nearest = hash_with(found(no_time_ms, 1));

    ASSERT_EQ(target.matching_bits(hash_with("")), 0U);

    for (uint64_t count = 0; count < surely_tried; ++count) {
        EXPECT_FALSE(target.is_nearer(hash_with(to_string(count)), nearest)) << count;
    }
}

TEST(NonceSearchTest, SearchesForAllItsTimeThoughItHasTheBits) {
    constexpr Milliseconds search_ms{50};
    const auto started = steady_clock::now();

    EXPECT_NE(found(search_ms, 0), "");
    EXPECT_GE(steady_clock::now() - started, search_ms);
}

TEST(NonceSearchTest, StopEndsASearchUnderWay) {
    constexpr Milliseconds under_way_ms{50};
    constexpr Milliseconds patience_ms{10000};
    NonceSearch search;
    auto nonce = async(launch::async, [&search] {
        return search.find(alice(), prefix(), no_time_ms, every_bit);
    });

    EXPECT_EQ(nonce.wait_for(under_way_ms), future_status::timeout);
    search.stop();
    ASSERT_EQ(nonce.wait_for(patience_ms), future_status::ready);
    EXPECT_FALSE(nonce.get().has_value());
}

TEST(NonceSearchTest, FindsNothingOnceStopped) {
    NonceSearch search;

    search.stop();
    EXPECT_FALSE(search.find(alice(), prefix(), no_time_ms, 0).has_value());
}

TEST(NonceSearchTest, LongestTimeIsNoneTooLong) {
    constexpr Milliseconds under_way_ms{50};
    NonceSearch search;
    const auto nonce = async(launch::async, [&search] {
        return search.find(alice(), prefix(), Milliseconds::max(), 0);
    });

    EXPECT_EQ(nonce.wait_for(under_way_ms), future_status::timeout);
    search.stop();
}

TEST(NonceSearchTest, WhatNoSearchCanDoIsRefused) {
    EXPECT_THROW((void)found(Milliseconds(-1), 0), invalid_argument);
    EXPECT_THROW((void)found(no_time_ms, every_bit + 1), invalid_argument);
}
