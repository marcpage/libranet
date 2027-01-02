#include <gtest/gtest.h>
#include <cstddef>
#include <stdexcept>

#include "drop/Target.hpp"
#include "storage/HashPrefix.hpp"
#include "types/Converter.hpp"

using drop::Target;
using std::byte;
using std::invalid_argument;
using std::size_t;
using storage::HashPrefix;
using types::Converter;

namespace {

// "user:alice", and its SHA-256 hash, as `sha256sum` gives it. In binary,
// its first byte is 1101 1010, and its last 1100 0100.
constexpr auto alice = "user:alice";
constexpr auto alice_hash = "dabd1db8d35ab13106274f61f1bf977812cce4f477b15014cf38fb796c50a4c4";
constexpr size_t last_byte = 31;

// The hash that differs from alice's in the bits set in mask, of the byte at
// index.
Target::Hash differing(size_t index, byte mask) {
    auto hash = Converter::bytes_of_hex(alice_hash);

    hash.at(index) ^= mask;
    return hash;
}

// Whether nearer is nearer alice than farther is, and farther no nearer than
// it.
bool is_only_nearer(const Target::Hash& nearer, const Target::Hash& farther) {
    const auto target = Target::of(alice);

    return target.is_nearer(nearer, farther) && !target.is_nearer(farther, nearer);
}

} // namespace

TEST(TargetTest, PrefixIsTheWholeHashOfTheText) {
    EXPECT_EQ(Target::of(alice).prefix(), HashPrefix::parse(alice_hash));
    EXPECT_EQ(Target::of("").prefix().to_string(),
              "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
}

TEST(TargetTest, TextIsHashedAsItsUtf8Bytes) {
    EXPECT_EQ(Target::of("user:zo\xC3\xAB").prefix().to_string(),
              "50aed394e447d77ae81b84c759c857a168cbefbd02efc11338803a0f64b4dbee");
}

TEST(TargetTest, TextThatIsNotUtf8IsRefused) {
    EXPECT_THROW((void)Target::of("user:zo\xEB"), invalid_argument);
}

TEST(TargetTest, MatchingBitsAreThoseBeforeTheFirstThatDiffers) {
    const auto target = Target::of(alice);

    EXPECT_EQ(target.matching_bits(differing(0, byte{0x80})), 0U);
    EXPECT_EQ(target.matching_bits(differing(0, byte{0x1F})), 3U);
    EXPECT_EQ(target.matching_bits(differing(1, byte{0xFF})), 8U);
    EXPECT_EQ(target.matching_bits(differing(last_byte, byte{0x01})), 255U);
    EXPECT_EQ(target.matching_bits(Converter::bytes_of_hex(alice_hash)), 256U);
}

TEST(TargetTest, HashSharingMoreBitsIsNearer) {
    EXPECT_TRUE(is_only_nearer(differing(1, byte{0xFF}), differing(0, byte{0x01})));
    EXPECT_TRUE(is_only_nearer(Converter::bytes_of_hex(alice_hash),
                               differing(last_byte, byte{0x01})));
}

// By the bits after the first that differs, whether the target's are 10, as at
// the end of its first byte, or 00, as at the end of its last.
TEST(TargetTest, HashSharingAsManyBitsIsNearerByThoseAfter) {
    EXPECT_TRUE(is_only_nearer(differing(0, byte{0x81}), differing(0, byte{0x82})));
    EXPECT_TRUE(
        is_only_nearer(differing(last_byte, byte{0x21}), differing(last_byte, byte{0x22})));
}

TEST(TargetTest, HashIsNoNearerThanItself) {
    const auto hash = differing(0, byte{0x01});

    EXPECT_FALSE(Target::of(alice).is_nearer(hash, hash));
}

TEST(TargetTest, HashOfAnotherLengthIsRefused) {
    const auto target = Target::of(alice);
    const auto whole = Converter::bytes_of_hex(alice_hash);
    const Target::Hash shorter(last_byte);
    const Target::Hash longer(last_byte + 2);

    EXPECT_THROW((void)target.matching_bits(shorter), invalid_argument);
    EXPECT_THROW((void)target.matching_bits(longer), invalid_argument);
    EXPECT_THROW((void)target.is_nearer(shorter, whole), invalid_argument);
    EXPECT_THROW((void)target.is_nearer(whole, longer), invalid_argument);
}
