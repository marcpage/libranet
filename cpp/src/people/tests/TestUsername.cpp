#include <gtest/gtest.h>
#include <array>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>

#include "drop/Target.hpp"
#include "people/Username.hpp"
#include "types/Converter.hpp"

using drop::Target;
using people::Username;
using std::array;
using std::invalid_argument;
using std::size_t;
using std::string;
using std::string_view;
using std::uint32_t;
using types::Converter;

namespace {

constexpr size_t most_characters = 64;

// What Python's str.strip takes off.
constexpr array<uint32_t, 29> white_space = {
    0x0009,
    0x000A,
    0x000B,
    0x000C,
    0x000D,
    0x001C,
    0x001D,
    0x001E,
    0x001F,
    0x0020,
    0x0085,
    0x00A0,
    0x1680,
    0x2000,
    0x2001,
    0x2002,
    0x2003,
    0x2004,
    0x2005,
    0x2006,
    0x2007,
    0x2008,
    0x2009,
    0x200A,
    0x2028,
    0x2029,
    0x202F,
    0x205F,
    0x3000,
};

string normalized(string_view text) {
    return Username::parse(text).to_string();
}

string repeated(string_view character, size_t count) {
    string text;

    for (size_t index = 0; index < count; ++index) {
        text += character;
    }

    return text;
}

// Why Username::parse() refuses text, or nothing when it does not.
string refusal(string_view text) {
    try {
        (void)Username::parse(text);
    } catch (const invalid_argument& error) {
        return error.what();
    }

    return {};
}

bool refused(string_view text) {
    return !refusal(text).empty();
}

} // namespace

// The expected answers below are what the Python node gives.

TEST(UsernameTest, WhiteSpaceAroundItIsRemoved) {
    EXPECT_EQ(normalized("  alice\t"), "alice");

    for (const auto character : white_space) {
        const auto space = Converter::utf8_of(character);
        auto text = repeated(space, 2);

        text += "alice";
        text += space;
        EXPECT_EQ(normalized(text), "alice") << "Code point " << character;
    }
}

TEST(UsernameTest, WhiteSpaceWithinItIsKept) {
    EXPECT_EQ(normalized(" alice  b\u00a0c "), "alice  b\u00a0c");
}

// A zero width space and a byte order mark are not white space.
TEST(UsernameTest, OtherInvisibleCharactersAroundItAreKept) {
    EXPECT_EQ(normalized("\u200balice\ufeff"), "\u200balice\ufeff");
}

TEST(UsernameTest, CaseIsFolded) {
    EXPECT_EQ(normalized("ALICE"), "alice");
    EXPECT_EQ(normalized("Stra\u00dfe"), "strasse");
}

TEST(UsernameTest, ItIsInNormalizationFormCHoweverItWasComposed) {
    EXPECT_EQ(normalized("JOS\u00c9"), "jos\u00e9");
    EXPECT_EQ(normalized("JOSE\u0301"), "jos\u00e9");
}

// Folding takes some characters apart, here "\u01f0" into "j" and its caron.
TEST(UsernameTest, WhatFoldingTakesApartIsComposedAgain) {
    EXPECT_EQ(normalized("\u01f0"), "\u01f0");
}

// Composed first, its iota is part of the letter before the cedilla when it is
// folded, and so is put before it.
TEST(UsernameTest, ItIsComposedBeforeItIsFolded) {
    EXPECT_EQ(normalized("\u03b1\u0327\u0345"), "\u03b1\u03b9\u0327");
}

TEST(UsernameTest, NormalizedUsernameIsKept) {
    EXPECT_EQ(normalized("\u6620\u753b \ud55c \U0001F3AC"), "\u6620\u753b \ud55c \U0001F3AC");
}

TEST(UsernameTest, EmptyUsernameIsRefused) {
    EXPECT_TRUE(refused(""));
    EXPECT_TRUE(refused("   "));
    EXPECT_TRUE(refused("\u3000"));
}

TEST(UsernameTest, LongestUsernameIsKept) {
    const auto longest = repeated("a", most_characters);

    EXPECT_EQ(normalized(longest), longest);
    EXPECT_TRUE(refused(longest + "a"));
}

TEST(UsernameTest, LengthIsInCharactersOnceNormalized) {
    EXPECT_EQ(normalized(repeated("E\u0301", most_characters)),
              repeated("\u00e9", most_characters));
    EXPECT_FALSE(refused(repeated("\U0001F3AC", most_characters) + " "));
    EXPECT_FALSE(refused(repeated("\u00df", most_characters / 2)));
    EXPECT_TRUE(refused(repeated("\u00df", (most_characters / 2) + 1)));
}

TEST(UsernameTest, ControlCharacterIsRefused) {
    EXPECT_TRUE(refused(string_view("al\0ice", 6)));
    EXPECT_TRUE(refused("al\nice"));
    EXPECT_TRUE(refused("al\x1Fice"));
    EXPECT_TRUE(refused("al\x7Fice"));
    EXPECT_TRUE(refused("al\u0080ice"));
    EXPECT_TRUE(refused("al\u009fice"));
    // Not white space, so not removed.
    EXPECT_TRUE(refused("alice\x1B"));
}

TEST(UsernameTest, TextThatIsNotUtf8IsRefused) {
    EXPECT_TRUE(refused("zo\xEB"));
    EXPECT_TRUE(refused("al\xED\xA0\x80ice"));
}

TEST(UsernameTest, RefusalDoesNotGiveTheUsername) {
    const auto reason = refusal("al\nice");

    EXPECT_FALSE(reason.empty());
    EXPECT_EQ(reason.find("ice"), string::npos);
}

TEST(UsernameTest, NormalizedUsernameNamesItsDrop) {
    EXPECT_EQ(Username::parse(" Alice ").drop_target().prefix(),
              Target::of("user:alice").prefix());
}
