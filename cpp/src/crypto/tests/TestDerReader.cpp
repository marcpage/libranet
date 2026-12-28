#include <gtest/gtest.h>
#include <cstddef>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "crypto/DerReader.hpp"
#include "crypto/tests/Fixtures.hpp"

using crypto::DerReader;
using fixtures::bytes;
using std::invalid_argument;
using std::size_t;
using std::string;
using std::string_view;
using std::to_integer;

namespace {

// The bytes that hex names, then size more, all zero.
DerReader::Data padded(string_view hex, size_t size) {
    auto der = bytes(hex);

    der.resize(der.size() + size);
    return der;
}

} // namespace

TEST(DerReaderTest, ReadsElementsInTurn) {
    // INTEGER 5, then an OCTET STRING of three bytes.
    const auto der = bytes("0201050403aabbcc");
    size_t offset = 0;
    const auto integer = DerReader::read(der, offset, der.size(), DerReader::integer_tag);

    EXPECT_EQ(integer.begin, 0U);
    EXPECT_EQ(integer.contents_start, 2U);
    EXPECT_EQ(integer.end, 3U);
    EXPECT_EQ(offset, 3U);

    const auto octets = DerReader::read(der, offset, der.size(), DerReader::octet_string_tag);

    EXPECT_EQ(octets.begin, 3U);
    EXPECT_EQ(octets.contents_start, 5U);
    EXPECT_EQ(octets.end, 8U);
    EXPECT_EQ(offset, der.size());
}

TEST(DerReaderTest, ReadsLengthsInTheirShortestForm) {
    struct Length {
        const char* header;
        size_t size;
    };

    // The least and the most that each number of length bytes holds, but for
    // the most that four do.
    for (const auto& length : {
             Length{"3000", 0},
             Length{"307f", 0x7F},
             Length{"308180", 0x80},
             Length{"3081ff", 0xFF},
             Length{"30820100", 0x100},
             Length{"3082ffff", 0xFFFF},
             Length{"3083010000", 0x10000},
             Length{"3083ffffff", 0xFFFFFF},
             Length{"308401000000", 0x1000000},
         }) {
        const auto der = padded(length.header, length.size);
        size_t offset = 0;
        const auto element = DerReader::read(der, offset, der.size(), DerReader::sequence_tag);

        EXPECT_EQ(element.end - element.contents_start, length.size) << length.header;
        EXPECT_EQ(element.end, der.size()) << length.header;
        EXPECT_EQ(offset, der.size()) << length.header;
    }
}

// Each EXPECT_THROW counts toward the complexity, as branches would.
// NOLINTBEGIN(readability-function-cognitive-complexity)
TEST(DerReaderTest, RefusesLengthsNotInTheirShortestForm) {
    for (const auto& malformed : {
             // In the long form, though they fit in the short one.
             padded("308100", 0),
             padded("30817f", 0x7F),
             // With a byte to spare.
             padded("30820080", 0x80),
             padded("3083000100", 0x100),
             padded("308400010000", 0x10000),
             // BER's indefinite length, which DER has not.
             padded("3080", 2),
             // Of more bytes than are read.
             padded("30850100000000", 0),
             padded("30ff", 0xFF),
         }) {
        size_t offset = 0;

        EXPECT_THROW((void)DerReader::read(malformed, offset, malformed.size(),
                                           DerReader::sequence_tag),
                     invalid_argument)
            << to_integer<int>(malformed.at(1));
        EXPECT_EQ(offset, 0U);
    }
}

TEST(DerReaderTest, RefusesWhatIsNotTheElement) {
    for (const string malformed : {
             "",
             // A tag alone.
             "30",
             // Another tag.
             "020105",
             // Cut short in the length, and in the contents.
             "3082",
             "308201",
             "3003aabb",
             "3081",
         }) {
        const auto der = bytes(malformed);
        size_t offset = 0;

        EXPECT_THROW((void)DerReader::read(der, offset, der.size(), DerReader::sequence_tag),
                     invalid_argument)
            << malformed;
    }
}

TEST(DerReaderTest, ReadsNothingPastTheLimit) {
    const auto der = bytes("3003aabbcc");

    for (size_t limit = 0; limit < der.size(); ++limit) {
        size_t offset = 0;

        EXPECT_THROW((void)DerReader::read(der, offset, limit, DerReader::sequence_tag),
                     invalid_argument)
            << limit;
    }

    // A limit past the end of the bytes, and an offset past the limit.
    size_t offset = 0;

    EXPECT_THROW((void)DerReader::read(der, offset, der.size() + 1, DerReader::sequence_tag),
                 invalid_argument);
    offset = 2;
    EXPECT_THROW((void)DerReader::read(der, offset, 1, DerReader::sequence_tag),
                 invalid_argument);
}
// NOLINTEND(readability-function-cognitive-complexity)
