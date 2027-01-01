#include <gtest/gtest.h>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>

#include "types/Converter.hpp"

using std::byte;
using std::invalid_argument;
using std::numeric_limits;
using std::out_of_range;
using std::size_t;
using std::string;
using std::string_view;
using std::u32string;
using std::uint16_t;
using std::uint32_t;
using std::uint64_t;
using std::chrono::microseconds;
using std::chrono::nanoseconds;
using std::chrono::system_clock;
using std::chrono::time_point;
using types::Converter;

namespace {

// Whether Converter::parse_hex() turns down hex_text as invalid.
bool hex_refused(string_view hex_text) {
    try {
        (void)Converter::parse_hex(hex_text);
    } catch (const invalid_argument&) {
        return true;
    }

    return false;
}

// Whether Converter::parse_decimal() turns down text as not a number, rather
// than as one too large.
bool decimal_refused(string_view text) {
    try {
        (void)Converter::parse_decimal<uint16_t>(text);
    } catch (const invalid_argument&) {
        return true;
    }

    return false;
}

// Whether Converter::utf8_of() turns down code_point as invalid.
bool code_point_refused(uint32_t code_point) {
    try {
        (void)Converter::utf8_of(code_point);
    } catch (const invalid_argument&) {
        return true;
    }

    return false;
}

// Whether Converter::next_code_point() turns down what is at cursor in text
// as invalid, and leaves cursor where it was.
bool character_refused(string_view text, size_t cursor = 0) {
    const auto start = cursor;

    try {
        (void)Converter::next_code_point(text, cursor);
    } catch (const invalid_argument&) {
        return start == cursor;
    }

    return false;
}

// Whether Converter::next_hex4() turns down what is at cursor in text as
// invalid, and leaves cursor where it was.
bool hex4_refused(string_view text, size_t cursor = 0) {
    const auto start = cursor;

    try {
        (void)Converter::next_hex4(text, cursor);
    } catch (const invalid_argument&) {
        return start == cursor;
    }

    return false;
}

} // namespace

TEST(ConverterTest, LowerCase) {
    EXPECT_EQ(Converter::lower_case("MiXeD 123"), "mixed 123");
}

TEST(ConverterTest, EqualIgnoringCase) {
    EXPECT_TRUE(Converter::equal_ignoring_case("MiXeD 123", "mIxEd 123"));
    EXPECT_TRUE(Converter::equal_ignoring_case("same", "same"));
    EXPECT_TRUE(Converter::equal_ignoring_case("", ""));
}

TEST(ConverterTest, EqualIgnoringCaseRefusesOtherText) {
    EXPECT_FALSE(Converter::equal_ignoring_case("close", "clothe"));
    // One starts with the other.
    EXPECT_FALSE(Converter::equal_ignoring_case("close", "closed"));
    EXPECT_FALSE(Converter::equal_ignoring_case("closed", "close"));
    EXPECT_FALSE(Converter::equal_ignoring_case("", "close"));
    // As far apart as a letter's cases, but not letters.
    EXPECT_FALSE(Converter::equal_ignoring_case("[", "{"));
}

TEST(ConverterTest, BytesOfTextReadBack) {
    const string text("a\0b", 3);

    EXPECT_EQ(Converter::bytes_of(text).size(), text.size());
    EXPECT_EQ(Converter::text_of(Converter::bytes_of(text)), text);
}

TEST(ConverterTest, HexOfBytes) {
    const Converter::Bytes bytes{
        byte{0x00},
        byte{0x0F},
        byte{0xA5},
        byte{0xFF},
    };

    EXPECT_EQ(Converter::hex_of(bytes), "000fa5ff");
    EXPECT_EQ(Converter::hex_of(Converter::Bytes{}), "");
}

TEST(ConverterTest, BytesOfHex) {
    const Converter::Bytes bytes{
        byte{0x00},
        byte{0x0F},
        byte{0xA5},
        byte{0xFF},
    };

    EXPECT_EQ(Converter::bytes_of_hex("000fa5ff"), bytes);
    EXPECT_EQ(Converter::bytes_of_hex("000Fa5FF"), bytes);
    EXPECT_EQ(Converter::bytes_of_hex(""), Converter::Bytes{});
}

TEST(ConverterTest, BytesOfHexRefusesWhatIsNot) {
    // Half a byte.
    EXPECT_THROW((void)Converter::bytes_of_hex("a"), invalid_argument);
    EXPECT_THROW((void)Converter::bytes_of_hex("a5f"), invalid_argument);
    EXPECT_THROW((void)Converter::bytes_of_hex("a5fg"), invalid_argument);
    EXPECT_THROW((void)Converter::bytes_of_hex("0x"), invalid_argument);
}

TEST(ConverterTest, BytesOfHexOfASizeNamesWhatIsNot) {
    const auto refusal = [](string_view hex) -> string {
        try {
            (void)Converter::bytes_of_hex(hex, 2, "A key");
        } catch (const invalid_argument& error) {
            return error.what();
        }

        return "";
    };

    EXPECT_EQ(Converter::bytes_of_hex("0Fa5", 2, "A key"),
              (Converter::Bytes{byte{0x0F}, byte{0xA5}}));
    EXPECT_EQ(refusal("0Fa5"), "");
    EXPECT_EQ(refusal("0Fa"), "A key must be 2 bytes in hex");
    EXPECT_EQ(refusal("0Fa5ff"), "A key must be 2 bytes in hex");
    EXPECT_EQ(refusal("0Fag"), "A key must be 2 bytes in hex");
}

TEST(ConverterTest, Trimmed) {
    EXPECT_EQ(Converter::trimmed(" \t\n\v\f\rtext with spaces\r\f\v\n\t "), "text with spaces");
    EXPECT_EQ(Converter::trimmed("untouched"), "untouched");
    EXPECT_EQ(Converter::trimmed(" \t\r\n"), "");
    EXPECT_EQ(Converter::trimmed(""), "");
}

TEST(ConverterTest, IsUtf8) {
    EXPECT_TRUE(Converter::is_utf8(""));
    EXPECT_TRUE(Converter::is_utf8("plain ASCII"));
    EXPECT_TRUE(Converter::is_utf8(string("a\0b", 3)));
    // U+00E9, U+20AC, U+1F511, and the last one there is, U+10FFFF.
    EXPECT_TRUE(Converter::is_utf8("\xC3\xA9\xE2\x82\xAC\xF0\x9F\x94\x91\xF4\x8F\xBF\xBF"));
    // U+0080, U+0800, U+D7FF, U+E000, and U+10000, each the first or last
    // a length or range takes.
    EXPECT_TRUE(Converter::is_utf8("\xC2\x80\xE0\xA0\x80\xED\x9F\xBF\xEE\x80\x80\xF0\x90\x80\x80"));
}

TEST(ConverterTest, IsUtf8RefusesWhatIsNot) {
    // A byte no character starts with.
    EXPECT_FALSE(Converter::is_utf8("\xFF"));
    EXPECT_FALSE(Converter::is_utf8("\x80"));
    // A '/' written in two bytes, where it takes one.
    EXPECT_FALSE(Converter::is_utf8("\xC0\xAF"));
    // U+07FF written in three bytes, where it takes two.
    EXPECT_FALSE(Converter::is_utf8("\xE0\x9F\xBF"));
    // U+FFFF written in four bytes, where it takes three.
    EXPECT_FALSE(Converter::is_utf8("\xF0\x8F\xBF\xBF"));
    // A surrogate, U+D800.
    EXPECT_FALSE(Converter::is_utf8("\xED\xA0\x80"));
    // One past U+10FFFF.
    EXPECT_FALSE(Converter::is_utf8("\xF4\x90\x80\x80"));
    // A character cut short, at the end and before more text.
    EXPECT_FALSE(Converter::is_utf8("ok\xE2\x82"));
    EXPECT_FALSE(Converter::is_utf8("\xE2\x82z"));
    // A byte after the second that is not one a character goes on with.
    EXPECT_FALSE(Converter::is_utf8("\xF0\x9F\x94\x41"));
}

TEST(ConverterTest, CodePointsReadBackFromUtf8) {
    // The first and last characters each length takes, and those on either
    // side of the surrogates.
    const u32string code_points{
        0x00U,
        0x7FU,
        0x80U,
        0x7FFU,
        0x800U,
        0xD7FFU,
        0xE000U,
        0xFFFFU,
        0x10000U,
        0x10FFFFU,
    };
    const string text("\x00\x7F\xC2\x80\xDF\xBF\xE0\xA0\x80\xED\x9F\xBF"
                      "\xEE\x80\x80\xEF\xBF\xBF\xF0\x90\x80\x80\xF4\x8F\xBF\xBF",
                      26);
    string written;
    u32string read;
    size_t cursor = 0;

    for (const auto code_point : code_points) {
        written += Converter::utf8_of(code_point);
    }

    while (cursor < text.size()) {
        read += static_cast<char32_t>(Converter::next_code_point(text, cursor));
    }

    EXPECT_EQ(written, text);
    EXPECT_EQ(read, code_points);
    EXPECT_EQ(cursor, text.size());
}

TEST(ConverterTest, CodePointsThatAreNoCharacterAreRefused) {
    // The first and last surrogates, one past the last character, and one
    // whose bits past those four bytes hold would leave U+10000.
    EXPECT_TRUE(code_point_refused(0xD800U));
    EXPECT_TRUE(code_point_refused(0xDFFFU));
    EXPECT_TRUE(code_point_refused(0x110000U));
    EXPECT_TRUE(code_point_refused(0x4010000U));
}

TEST(ConverterTest, NextCodePointRefusesWhatIsNotUtf8) {
    EXPECT_TRUE(character_refused("\x80"));
    EXPECT_TRUE(character_refused("\xC0\xAF"));
    EXPECT_TRUE(character_refused("\xED\xA0\x80"));
    // Cut short, and in the middle of a character.
    EXPECT_TRUE(character_refused("ok\xE2\x82", 2));
    EXPECT_TRUE(character_refused("\xE2\x82\xAC", 1));
    // At the end, and past it.
    EXPECT_TRUE(character_refused(""));
    EXPECT_TRUE(character_refused("ok", 2));
    EXPECT_TRUE(character_refused("ok", 3));
}

TEST(ConverterTest, ParseHex) {
    constexpr uint64_t two_digits = 0xA5;

    EXPECT_EQ(Converter::parse_hex(""), 0U);
    EXPECT_EQ(Converter::parse_hex("a5"), two_digits);
    EXPECT_EQ(Converter::parse_hex("A5"), two_digits);
    EXPECT_EQ(Converter::parse_hex("ffffffffffffffff"), numeric_limits<uint64_t>::max());
}

TEST(ConverterTest, ParseHexRefusesWhatIsNot) {
    EXPECT_TRUE(hex_refused("g"));
    EXPECT_TRUE(hex_refused("G"));
    EXPECT_TRUE(hex_refused("a5g"));
    EXPECT_TRUE(hex_refused("0xa5"));
    EXPECT_TRUE(hex_refused("-1"));
    EXPECT_TRUE(hex_refused(" a5"));
    EXPECT_TRUE(hex_refused(string_view("a\0", 2)));
    EXPECT_TRUE(hex_refused("\xE1"));
}

TEST(ConverterTest, ParseHexRefusesMoreDigitsThanFit) {
    EXPECT_THROW((void)Converter::parse_hex("10000000000000000"), invalid_argument);
}

TEST(ConverterTest, ParseDecimal) {
    EXPECT_EQ(Converter::parse_decimal<uint16_t>("0"), 0U);
    EXPECT_EQ(Converter::parse_decimal<uint16_t>("0080"), 80U);
    EXPECT_EQ(Converter::parse_decimal<uint16_t>("65535"),
              numeric_limits<uint16_t>::max());
    EXPECT_EQ(Converter::parse_decimal<uint64_t>("18446744073709551615"),
              numeric_limits<uint64_t>::max());
}

// What is not digits is told from a number too large, even where text is both.
TEST(ConverterTest, ParseDecimalRefusesWhatIsNot) {
    EXPECT_TRUE(decimal_refused(""));
    EXPECT_TRUE(decimal_refused("abc"));
    EXPECT_TRUE(decimal_refused("80abc"));
    EXPECT_TRUE(decimal_refused("+5"));
    EXPECT_TRUE(decimal_refused("-1"));
    EXPECT_TRUE(decimal_refused(" 5"));
    EXPECT_TRUE(decimal_refused("5 "));
    EXPECT_TRUE(decimal_refused("5.0"));
    EXPECT_TRUE(decimal_refused("99999999999999999999abc"));
    EXPECT_TRUE(decimal_refused(string_view("5\0", 2)));
}

TEST(ConverterTest, ParseDecimalRefusesMoreThanFits) {
    EXPECT_THROW((void)Converter::parse_decimal<uint16_t>("65536"), out_of_range);
    EXPECT_THROW((void)Converter::parse_decimal<uint64_t>("18446744073709551616"),
                 out_of_range);
}

TEST(ConverterTest, NextHex4) {
    constexpr string_view text = "20aCFFFF0";
    size_t cursor = 0;

    EXPECT_EQ(Converter::next_hex4(text, cursor), 0x20ACU);
    EXPECT_EQ(cursor, 4U);
    EXPECT_EQ(Converter::next_hex4(text, cursor), 0xFFFFU);
    EXPECT_EQ(cursor, 8U);
}

TEST(ConverterTest, NextHex4RefusesWhatIsNot) {
    EXPECT_TRUE(hex4_refused("12G4"));
    EXPECT_TRUE(hex4_refused("0x12"));
    EXPECT_TRUE(hex4_refused("12\""));
    // Too few digits, at the end and past it.
    EXPECT_TRUE(hex4_refused("20a"));
    EXPECT_TRUE(hex4_refused("20ac", 1));
    EXPECT_TRUE(hex4_refused("20ac", 4));
    EXPECT_TRUE(hex4_refused("20ac", 5));
}

TEST(ConverterTest, UnixSecondsAreToTheMicrosecond) {
    const time_point<system_clock, microseconds> when(microseconds(1'500'000));
    const time_point<system_clock, nanoseconds> later(nanoseconds(1'500'000'999));

    EXPECT_DOUBLE_EQ(Converter::unix_seconds(when), 1.5);
    EXPECT_DOUBLE_EQ(Converter::unix_seconds(later), 1.5);
}
