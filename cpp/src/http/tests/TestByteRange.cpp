#include <gtest/gtest.h>
#include <cstdint>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

#include "http/ByteRange.hpp"

using http::ByteRange;
using std::invalid_argument;
using std::nullopt;
using std::numeric_limits;
using std::optional;
using std::string;
using std::string_view;
using std::uint64_t;

namespace {

constexpr uint64_t file_size = 1000;
constexpr auto largest = numeric_limits<uint64_t>::max();

// The Content-Range that answers text, a Range field's value, for a file of
// size bytes, or none when the field is ignored.
optional<string> answer(string_view text, uint64_t size = file_size) {
    const auto range = ByteRange::try_parse(text, size);

    if (!range) {
        return nullopt;
    }

    return range->content_range();
}

// Whether text, a Range field's value, is ignored.
bool ignored(string_view text) {
    return !ByteRange::try_parse(text, file_size).has_value();
}

// Whether ByteRange turns down span, of a file of file_size, as invalid.
bool refused(ByteRange::Span span) {
    try {
        (void)ByteRange(span, file_size);
    } catch (const invalid_argument&) {
        return true;
    }

    return false;
}

} // namespace

TEST(ByteRangeTest, EachFormIsRead) {
    EXPECT_EQ(answer("bytes=0-499"), "bytes 0-499/1000");
    EXPECT_EQ(answer("bytes=500-"), "bytes 500-999/1000");
    EXPECT_EQ(answer("bytes=-300"), "bytes 700-999/1000");
    EXPECT_EQ(answer("bytes=999-999"), "bytes 999-999/1000");
    EXPECT_EQ(answer("bytes=0-"), "bytes 0-999/1000");
    EXPECT_EQ(answer("bytes=007-008"), "bytes 7-8/1000");
}

TEST(ByteRangeTest, SaysWhichBytesItHolds) {
    constexpr ByteRange::Span span{100, 300};
    const ByteRange range(span, file_size);

    EXPECT_TRUE(range.is_satisfiable());
    EXPECT_EQ(range.start(), 100);
    EXPECT_EQ(range.size(), 200);
    EXPECT_EQ(range.file_size(), file_size);
    EXPECT_EQ(range.content_range(), "bytes 100-299/1000");
}

TEST(ByteRangeTest, UnitIsReadWhateverItsCase) {
    EXPECT_EQ(answer("Bytes=10-19"), "bytes 10-19/1000");
    EXPECT_EQ(answer("BYTES=10-19"), "bytes 10-19/1000");
}

TEST(ByteRangeTest, WhitespaceAndEmptyElementsArePassedOver) {
    EXPECT_EQ(answer("bytes = 10-19 "), "bytes 10-19/1000");
    EXPECT_EQ(answer("bytes=,10-19,"), "bytes 10-19/1000");
    EXPECT_EQ(answer("bytes= , \t10-19 , "), "bytes 10-19/1000");
}

TEST(ByteRangeTest, RangePastTheEndIsCutThere) {
    EXPECT_EQ(answer("bytes=900-1999"), "bytes 900-999/1000");
    EXPECT_EQ(answer("bytes=900-1000"), "bytes 900-999/1000");
    EXPECT_EQ(answer("bytes=-5000"), "bytes 0-999/1000");
}

TEST(ByteRangeTest, RangeHoldingNoBytesIsNotSatisfiable) {
    EXPECT_EQ(answer("bytes=1000-"), "bytes */1000");
    EXPECT_EQ(answer("bytes=1000-1500"), "bytes */1000");
    EXPECT_EQ(answer("bytes=5000-6000"), "bytes */1000");
    EXPECT_EQ(answer("bytes=-0"), "bytes */1000");
    EXPECT_EQ(answer("bytes=0-", 0), "bytes */0");
    EXPECT_EQ(answer("bytes=0-0", 0), "bytes */0");
    EXPECT_EQ(answer("bytes=-5", 0), "bytes */0");
    EXPECT_FALSE(ByteRange({file_size, file_size}, file_size).is_satisfiable());
}

// 18446744073709551615 is the largest number 64 bits hold.
TEST(ByteRangeTest, NumbersTooLargeToHoldArePastTheEnd) {
    EXPECT_EQ(answer("bytes=5-18446744073709551615"), "bytes 5-999/1000");
    EXPECT_EQ(answer("bytes=5-18446744073709551616"), "bytes 5-999/1000");
    EXPECT_EQ(answer("bytes=-99999999999999999999999"), "bytes 0-999/1000");
    EXPECT_EQ(answer("bytes=99999999999999999999999-"), "bytes */1000");
    EXPECT_EQ(answer("bytes=0-99999999999999999999999", largest),
              "bytes 0-18446744073709551614/18446744073709551615");
}

TEST(ByteRangeTest, MoreThanOneRangeIsIgnored) {
    EXPECT_TRUE(ignored("bytes=0-4,10-14"));
    EXPECT_TRUE(ignored("bytes=0-4, -5"));
    EXPECT_TRUE(ignored("bytes=0-4,,0-4"));
}

TEST(ByteRangeTest, AnotherUnitIsIgnored) {
    EXPECT_TRUE(ignored("items=0-4"));
    EXPECT_TRUE(ignored("byte=0-4"));
    EXPECT_TRUE(ignored("=0-4"));
}

TEST(ByteRangeTest, WhatCannotBeReadIsIgnored) {
    EXPECT_TRUE(ignored(""));
    EXPECT_TRUE(ignored("bytes"));
    EXPECT_TRUE(ignored("0-499"));
    EXPECT_TRUE(ignored("bytes="));
    EXPECT_TRUE(ignored("bytes=,"));
    EXPECT_TRUE(ignored("bytes=-"));
    EXPECT_TRUE(ignored("bytes=5"));
    EXPECT_TRUE(ignored("bytes=abc"));
    EXPECT_TRUE(ignored("bytes=5-4"));
    EXPECT_TRUE(ignored("bytes=1-2-3"));
    EXPECT_TRUE(ignored("bytes=--5"));
    EXPECT_TRUE(ignored("bytes=+1-2"));
    EXPECT_TRUE(ignored("bytes=0x1-2"));
    EXPECT_TRUE(ignored("bytes=1 -2"));
    // An Arabic-Indic "3".
    EXPECT_TRUE(ignored("bytes=\xD9\xA3-4"));
}

TEST(ByteRangeTest, SpanOutsideTheFileIsRefused) {
    EXPECT_TRUE(refused({6, 5}));
    EXPECT_TRUE(refused({0, file_size + 1}));
    EXPECT_FALSE(refused({0, file_size}));
}
