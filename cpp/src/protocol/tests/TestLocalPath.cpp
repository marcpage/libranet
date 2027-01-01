#include <gtest/gtest.h>
#include <optional>
#include <stdexcept>
#include <string>

#include "protocol/LocalPath.hpp"

using protocol::LocalPath;
using std::invalid_argument;
using std::nullopt;
using std::string;

namespace {

// Text as LocalPath::parse() reads it.
string normalized(const string& text) {
    return LocalPath::parse(text).to_string();
}

// Whether LocalPath::parse() turns down text, giving reason among its why.
bool refused(const string& text, const string& reason) {
    try {
        (void)LocalPath::parse(text);
    } catch (const invalid_argument& error) {
        return string(error.what()).find(reason) != string::npos;
    }

    return false;
}

} // namespace

TEST(LocalPathTest, NormalizedPathIsKept) {
    for (const auto* const path :
         {"/", "/home", "/home/me/My Pictures", "/Am\u00e9lie/a\\b/%2e%2e"}) {
        EXPECT_EQ(normalized(path), path);
    }
}

TEST(LocalPathTest, RedundantSeparatorsAreLeftOut) {
    EXPECT_EQ(normalized("/home/me/"), "/home/me");
    EXPECT_EQ(normalized("/home///me//"), "/home/me");
    EXPECT_EQ(normalized("//home/me"), "/home/me");
    EXPECT_EQ(normalized("///"), "/");
}

TEST(LocalPathTest, DotSegmentsAreLeftOut) {
    EXPECT_EQ(normalized("/./home/./me/."), "/home/me");
    EXPECT_EQ(normalized("/."), "/");
}

// Only a segment that is "." or ".." whole is anything but a name.
TEST(LocalPathTest, DotsWithinASegmentAreKept) {
    EXPECT_EQ(normalized("/.hidden/.../..a/b."), "/.hidden/.../..a/b.");
}

TEST(LocalPathTest, RelativePathIsRefused) {
    for (const auto* const path : {"", ".", "home/me", "./home", "~/Pictures"}) {
        EXPECT_TRUE(refused(path, "must be absolute")) << path;
    }
}

TEST(LocalPathTest, ParentSegmentIsRefused) {
    for (const auto* const path : {"/..", "/../home", "/home/../me", "/home/.."}) {
        EXPECT_TRUE(refused(path, "\"..\" segment")) << path;
    }
}

TEST(LocalPathTest, NulIsRefused) {
    EXPECT_TRUE(refused(string("/home/a\0b", 9), "NUL"));
}

TEST(LocalPathTest, RefusalNamesThePath) {
    EXPECT_TRUE(refused("home/me", ": home/me"));
    EXPECT_TRUE(refused("/home/../me", ": /home/../me"));
}

// Known answers, from the Python node's identifier().
TEST(LocalPathTest, RequestIdIsThePythonNodes) {
    EXPECT_EQ(LocalPath::request_id({"/home/me/Pictures"}), "7a85694611102783");
    EXPECT_EQ(LocalPath::request_id({"/home/me/Am\u00e9lie"}), "8679401431f975ed");
    EXPECT_EQ(LocalPath::request_id({"sha-256/abc", "/home/me/Pictures"}), "f0deac373716e0fe");
}

TEST(LocalPathTest, RequestIdIsReadInEitherCase) {
    EXPECT_EQ(LocalPath::try_parse_request_id("7a85694611102783"), "7a85694611102783");
    EXPECT_EQ(LocalPath::try_parse_request_id("8679401431F975eD"), "8679401431f975ed");
}

TEST(LocalPathTest, OtherTextIsNotARequestId) {
    for (const auto* const text :
         {"", "7a8569461110278", "7a856946111027830", "7a8569461110278g", "7a85694611102783 "}) {
        EXPECT_EQ(LocalPath::try_parse_request_id(text), nullopt) << text;
    }
}

TEST(LocalPathTest, RequestIdKeepsPartsApart) {
    EXPECT_NE(LocalPath::request_id({"ab", "c"}), LocalPath::request_id({"a", "bc"}));
}
