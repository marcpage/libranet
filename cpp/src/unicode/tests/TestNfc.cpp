#include <gtest/gtest.h>
#include <stdexcept>
#include <string>

#include "unicode/Nfc.hpp"

using std::invalid_argument;
using std::string;
using unicode::Nfc;

namespace {

// Whether Nfc::normalize() turns down text as invalid.
bool refused(const string& text) {
    try {
        (void)Nfc::normalize(text);
    } catch (const invalid_argument&) {
        return true;
    }

    return false;
}

// Whether Nfc::normalize() gives text back as it is.
bool kept(const string& text) {
    return Nfc::normalize(text) == text;
}

} // namespace

// The expected answers below are what Python's unicodedata.normalize("NFC")
// gives, as the Python node normalizes.

TEST(NfcTest, NormalizedTextIsKept) {
    EXPECT_TRUE(kept(""));
    EXPECT_TRUE(kept("correct horse battery staple"));
    EXPECT_TRUE(kept("Am\u00e9lie"));
    EXPECT_TRUE(kept("\u6620\u753b \U0001F3AC"));
}

TEST(NfcTest, CombiningMarksAreComposed) {
    EXPECT_EQ(Nfc::normalize("Ame\u0301lie"), "Am\u00e9lie");
    EXPECT_EQ(Nfc::normalize("A\u030a"), "\u00c5");
    EXPECT_EQ(Nfc::normalize("o\u0302\u0301"), "\u1ed1");
}

// Marks on one letter that do not interact have one order, whatever order
// they were typed in.
TEST(NfcTest, CombiningMarksAreOrdered) {
    EXPECT_EQ(Nfc::normalize("s\u0307\u0323"), "\u1e69");
    EXPECT_EQ(Nfc::normalize("s\u0323\u0307"), "\u1e69");
    EXPECT_EQ(Nfc::normalize("q\u0307\u0323"), "q\u0323\u0307");
}

TEST(NfcTest, HangulIsComposed) {
    EXPECT_EQ(Nfc::normalize("\u1112\u1161\u11ab"), "\ud55c");
}

// The ohm, kelvin, and angstrom signs are only ever the letters they look
// like.
TEST(NfcTest, SingletonsAreReplaced) {
    EXPECT_EQ(Nfc::normalize("\u2126\u212a\u212b"), "\u03a9K\u00c5");
}

// U+0958 is among the characters Unicode excludes from composition.
TEST(NfcTest, ExcludedCharactersStayDecomposed) {
    EXPECT_EQ(Nfc::normalize("\u0958"), "\u0915\u093c");
    EXPECT_TRUE(kept("\u0915\u093c"));
}

// Only Form KC replaces a ligature, a superscript, or a full-width letter.
TEST(NfcTest, CompatibilityCharactersAreKept) {
    EXPECT_TRUE(kept("\ufb01\u00b2\uff21"));
}

TEST(NfcTest, CaseAndWhiteSpaceAreKept) {
    EXPECT_TRUE(kept(" \tPass Word\r\n"));
}

TEST(NfcTest, NulIsKept) {
    const string nul(1, '\0');

    EXPECT_EQ(Nfc::normalize("e\u0301" + nul + "e\u0301"), "\u00e9" + nul + "\u00e9");
}

TEST(NfcTest, ByteOrderMarkIsKept) {
    EXPECT_TRUE(kept("\ufeff"));
    EXPECT_TRUE(kept("\ufeff\ufeffa\ufeff"));
}

TEST(NfcTest, LeadingCombiningMarkIsKept) {
    EXPECT_TRUE(kept("\u0301a"));
}

TEST(NfcTest, TextThatIsNotUtf8IsRefused) {
    EXPECT_TRUE(refused("\xff"));
    EXPECT_TRUE(refused("Am\xe9lie"));        // Latin-1
    EXPECT_TRUE(refused("\x80"));             // A continuation byte alone
    EXPECT_TRUE(refused("a\xc3"));            // Cut short
    EXPECT_TRUE(refused("\xc0\xaf"));         // Longer than it need be
    EXPECT_TRUE(refused("\xed\xa0\x80"));     // A surrogate
    EXPECT_TRUE(refused("\xf4\x90\x80\x80")); // Past U+10FFFF
}
