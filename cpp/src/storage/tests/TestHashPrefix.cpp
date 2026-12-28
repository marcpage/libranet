#include <gtest/gtest.h>
#include <cstddef>
#include <stdexcept>
#include <string>

#include "storage/HashPrefix.hpp"
#include "storage/Identifier.hpp"
#include "storage/tests/Fixtures.hpp"

using fixtures::hello_hash;
using std::invalid_argument;
using std::size_t;
using std::string;
using storage::HashPrefix;
using storage::Identifier;

namespace {

// Whether HashPrefix::parse() turns down text as invalid.
bool refused(const string& text) {
    try {
        (void)HashPrefix::parse(text);
    } catch (const invalid_argument&) {
        return true;
    }

    return false;
}

// How many leading bits the prefixes left and right share.
size_t matching_bits(const string& left, const string& right) {
    return HashPrefix::parse(left).matching_bits(HashPrefix::parse(right));
}

// The prefixes covering what shares bits leading bits with 2cf2, each followed
// by a space.
string covering(size_t bits) {
    string prefixes;

    for (const auto& prefix : HashPrefix::parse("2cf2").prefixes_covering(bits)) {
        prefixes += prefix.to_string() + " ";
    }

    return prefixes;
}

} // namespace

TEST(HashPrefixTest, DigitsAndBits) {
    const auto prefix = HashPrefix::parse("2cf2");

    EXPECT_EQ(prefix.to_string(), "2cf2");
    EXPECT_EQ(prefix.bits(), 16U);
}

// A prefix may be as long as a SHA-256 hash, or as short as one digit
// (HttpApi §6).
TEST(HashPrefixTest, OneDigitToAWholeHash) {
    const auto digit = HashPrefix::parse("2");
    const auto whole = HashPrefix::parse(hello_hash);

    EXPECT_EQ(digit.bits(), 4U);
    EXPECT_EQ(whole.to_string(), hello_hash);
    EXPECT_EQ(whole.bits(), 256U);
}

// Hashes should be in lower case, but upper and mixed case are taken, and
// kept in lower case (HttpApi §5.4).
TEST(HashPrefixTest, UpperOrMixedCaseIsKeptInLowerCase) {
    EXPECT_EQ(HashPrefix::parse("2CF2").to_string(), "2cf2");
    EXPECT_EQ(HashPrefix::parse("2Cf2DbA").to_string(), "2cf2dba");
}

TEST(HashPrefixTest, EmptyOrLongerThanAHashIsRefused) {
    EXPECT_TRUE(refused(""));
    EXPECT_TRUE(refused(string(hello_hash) + "0"));
}

TEST(HashPrefixTest, NotHexIsRefused) {
    EXPECT_TRUE(refused("g"));
    EXPECT_TRUE(refused("2cf2 "));
    EXPECT_TRUE(refused(" 2cf2"));
    EXPECT_TRUE(refused("0x2c"));
    EXPECT_TRUE(refused("2c.f"));
    EXPECT_TRUE(refused("sha256/2cf2"));
    EXPECT_TRUE(refused(string("2c\0f", 4)));
}

// Each digit two prefixes agree on is four bits, up to as many as the
// shorter has.
TEST(HashPrefixTest, SharedDigitsAreFourBitsEach) {
    EXPECT_EQ(matching_bits("2cf2", "2cf2"), 16U);
    EXPECT_EQ(matching_bits("2cf2", "2c"), 8U);
    EXPECT_EQ(matching_bits("2cf2", "2cf24dba"), 16U);
    EXPECT_EQ(matching_bits("2cf2", "2CF2"), 16U);
}

// Bits, not digits: two digits that differ share their top bits, down to
// the first that differs.
TEST(HashPrefixTest, DifferingDigitsShareTheirTopBits) {
    EXPECT_EQ(matching_bits("8", "9"), 3U); // 1000, 1001
    EXPECT_EQ(matching_bits("8", "a"), 2U); // 1010
    EXPECT_EQ(matching_bits("8", "c"), 1U); // 1100
    EXPECT_EQ(matching_bits("8", "7"), 0U); // 0111
    EXPECT_EQ(matching_bits("0", "f"), 0U);
    EXPECT_EQ(matching_bits("0", "1"), 3U);
    EXPECT_EQ(matching_bits("2c0", "2c1"), 11U);
    EXPECT_EQ(matching_bits("2c0f", "2c8f"), 8U);
}

TEST(HashPrefixTest, MatchingIsTheSameEitherWayRound) {
    EXPECT_EQ(matching_bits("9", "8"), 3U);
    EXPECT_EQ(matching_bits("2c", "2cf2"), 8U);
    EXPECT_EQ(matching_bits("2c1", "2c0"), 11U);
}

// The identifier's hash is compared, "2cf24dba..." for "hello".
TEST(HashPrefixTest, MatchingBitsWithAnIdentifier) {
    const Identifier identifier("sha256", hello_hash);

    EXPECT_EQ(HashPrefix::parse("2cf2").matching_bits(identifier), 16U);
    EXPECT_EQ(HashPrefix::parse("2cf3").matching_bits(identifier), 15U);
    EXPECT_EQ(HashPrefix::parse("2CF24D").matching_bits(identifier), 24U);
    EXPECT_EQ(HashPrefix::parse("d").matching_bits(identifier), 0U);
}

// Up to the last digit of the hash, which for "hello" is 4.
TEST(HashPrefixTest, WholeHashMatchesEveryBitOfItsIdentifier) {
    const string hash(hello_hash);
    const Identifier identifier("sha256", hash);
    const auto last_differs = hash.substr(0, hash.size() - 1) + "5";

    EXPECT_EQ(HashPrefix::parse(hash).matching_bits(identifier), 256U);
    EXPECT_EQ(HashPrefix::parse(last_differs).matching_bits(identifier), 255U);
}

TEST(HashPrefixTest, EmptyIdentifierSharesNoBits) {
    const Identifier empty;

    EXPECT_EQ(HashPrefix::parse("2cf2").matching_bits(empty), 0U);
}

// Prefixes are kept in lower case, so the case one was given in is no part
// of it.
TEST(HashPrefixTest, SameDigitsAreEqual) {
    const auto prefix = HashPrefix::parse("2cf2");

    EXPECT_TRUE(prefix == HashPrefix::parse("2CF2"));
    EXPECT_FALSE(prefix != HashPrefix::parse("2CF2"));
}

// A longer prefix is another, though every bit the two have matches.
TEST(HashPrefixTest, OtherDigitsAreNotEqual) {
    const auto prefix = HashPrefix::parse("2cf2");

    EXPECT_TRUE(prefix != HashPrefix::parse("2cf3"));
    EXPECT_FALSE(prefix == HashPrefix::parse("2cf3"));
    EXPECT_TRUE(prefix != HashPrefix::parse("2cf24"));
}

TEST(HashPrefixTest, OrderedByItsDigits) {
    const auto prefix = HashPrefix::parse("2cf2");

    EXPECT_TRUE(prefix < HashPrefix::parse("2cfa"));
    EXPECT_TRUE(prefix < HashPrefix::parse("2cf20"));
    EXPECT_FALSE(HashPrefix::parse("2cfa") < prefix);
    EXPECT_FALSE(prefix < HashPrefix::parse("2CF2"));
}

TEST(HashPrefixTest, PrefersMoreMatchingBitsThenTheFirstInOrder) {
    const auto prefix = HashPrefix::parse("2cf2");
    const Identifier best("sha256", hello_hash);
    const Identifier zeros("sha256", string(64, '0'));
    const Identifier ones("sha256", string(64, '1'));
    const Identifier eights("sha256", string(64, '8'));

    EXPECT_TRUE(prefix.is_better_match(best, zeros));
    EXPECT_FALSE(prefix.is_better_match(zeros, best));
    // Each shares two bits with it, and the next two none.
    EXPECT_TRUE(prefix.is_better_match(zeros, ones));
    EXPECT_FALSE(prefix.is_better_match(ones, zeros));
    EXPECT_TRUE(prefix.is_better_match(ones, eights));
    EXPECT_FALSE(prefix.is_better_match(best, best));
}

TEST(HashPrefixTest, CoveringPrefixesShareTheBits) {
    EXPECT_EQ(covering(16), "2cf2 ");
    EXPECT_EQ(covering(11), "2c ");
    EXPECT_EQ(covering(4), "2 ");
    EXPECT_EQ(covering(3), "2 3 ");
    EXPECT_EQ(covering(1), "0 1 2 3 4 5 6 7 ");
    EXPECT_EQ(covering(0), "0 1 2 3 4 5 6 7 8 9 a b c d e f ");
}
