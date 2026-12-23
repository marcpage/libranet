#include <gtest/gtest.h>
#include <stdexcept>
#include <string>

#include "bundle/EntryPath.hpp"

using bundle::EntryPath;

namespace {

// Why EntryPath::parse() turns down text as invalid, or nothing if it does
// not.
std::string refusal(const std::string& text) {
    try {
        (void)EntryPath::parse(text);
    } catch (const std::invalid_argument& error) {
        return error.what();
    }

    return "";
}

// Whether EntryPath::parse() turns down text, giving reason among its why.
bool refused(const std::string& text, const std::string& reason) {
    return refusal(text).find(reason) != std::string::npos;
}

// Whether EntryPath::parse() takes text, and keeps it as it is.
bool kept(const std::string& text) {
    return EntryPath::parse(text).to_string() == text;
}

} // namespace

TEST(EntryPathTest, OneSegmentOrMany) {
    EXPECT_TRUE(kept("README.md"));
    EXPECT_TRUE(kept("docs/Specification.md"));
    EXPECT_TRUE(kept("a/b/c/d"));
}

// Only a segment that is "." or ".." whole is refused.
TEST(EntryPathTest, DotsWithinASegmentAreKept) {
    EXPECT_TRUE(kept(".hidden"));
    EXPECT_TRUE(kept("..."));
    EXPECT_TRUE(kept("docs/..a"));
    EXPECT_TRUE(kept("a../b."));
}

// Nothing but "/" separates segments, and no character is decoded.
TEST(EntryPathTest, OtherCharactersAreKept) {
    EXPECT_TRUE(kept(" "));
    EXPECT_TRUE(kept("a\\..\\b"));
    EXPECT_TRUE(kept("%2e%2e/a%2Fb"));
    EXPECT_TRUE(kept("films/Am\u00e9lie \u6620\u753b.mp4"));
}

TEST(EntryPathTest, EmptySegmentIsRefused) {
    const std::string reason = "must not be empty";

    EXPECT_TRUE(refused("", reason));
    EXPECT_TRUE(refused("/", reason));
    EXPECT_TRUE(refused("/docs", reason));
    EXPECT_TRUE(refused("docs/", reason));
    EXPECT_TRUE(refused("docs//index.html", reason));
}

TEST(EntryPathTest, DotSegmentIsRefused) {
    const std::string reason = "\".\" segment";

    EXPECT_TRUE(refused(".", reason));
    EXPECT_TRUE(refused("./docs", reason));
    EXPECT_TRUE(refused("docs/.", reason));
    EXPECT_TRUE(refused("docs/./index.html", reason));
}

TEST(EntryPathTest, ParentSegmentIsRefused) {
    const std::string reason = "\"..\" segment";

    EXPECT_TRUE(refused("..", reason));
    EXPECT_TRUE(refused("../docs", reason));
    EXPECT_TRUE(refused("docs/..", reason));
    EXPECT_TRUE(refused("docs/../index.html", reason));
}

TEST(EntryPathTest, NulIsRefused) {
    const std::string nul(1, '\0');

    EXPECT_TRUE(refused(nul, "NUL"));
    EXPECT_TRUE(refused("docs/a" + nul + "b", "NUL"));
}

TEST(EntryPathTest, RefusalNamesThePath) {
    EXPECT_TRUE(refused("docs/../index.html", ": docs/../index.html"));
    EXPECT_TRUE(refused("docs//index.html", ": docs//index.html"));
}

TEST(EntryPathTest, ComparedByteForByte) {
    const auto path = EntryPath::parse("docs/a");

    EXPECT_TRUE(path == EntryPath::parse("docs/a"));
    EXPECT_FALSE(path != EntryPath::parse("docs/a"));
    EXPECT_TRUE(path != EntryPath::parse("Docs/a"));
    EXPECT_FALSE(path == EntryPath::parse("Docs/a"));
}

// Bytes are ordered as unsigned, so one beyond ASCII comes after all of it.
TEST(EntryPathTest, OrderedByItsBytes) {
    const auto path = EntryPath::parse("docs/a");

    EXPECT_TRUE(path < EntryPath::parse("docs/b"));
    EXPECT_TRUE(path < EntryPath::parse("docs/\u00e9"));
    EXPECT_TRUE(EntryPath::parse("docs") < path);
    EXPECT_FALSE(path < EntryPath::parse("docs/a"));
}
