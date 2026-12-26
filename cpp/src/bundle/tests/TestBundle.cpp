#include <gtest/gtest.h>
#include <cstdint>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <variant>

#include "bundle/Bundle.hpp"
#include "bundle/EntryPath.hpp"
#include "types/Json.hpp"

using bundle::Bundle;
using bundle::EntryPath;
using types::Json;

namespace {

std::string nul() {
    return std::string(1, '\0');
}

// What text holds, as a Kind. Throws std::bad_variant_access when it is
// another kind.
template<typename Kind>
Kind read(const std::string& text) {
    return std::get<Kind>(Bundle::parse(text).contents());
}

// A file with these fields after its two parts, as ", \"sizes\": [1, 2]".
std::string file_with(const std::string& fields) {
    return R"({"contents": ["sha256/aaaa", "sha1/bbbb"])" + fields + "}";
}

// A file with these fields in its metadata.
std::string file_recording(const std::string& metadata) {
    return file_with(R"(, "metadata": {)" + metadata + "}");
}

// The content type of a file given this one, which is written in JSON.
std::optional<std::string> content_type(const std::string& text) {
    return read<Bundle::File>(file_recording(R"("content_type": ")" + text + "\""))
        .metadata()
        .content_type;
}

// Why Bundle::parse() turns down text as invalid, or nothing if it does not.
std::string refusal(const std::string& text) {
    try {
        (void)Bundle::parse(text);
    } catch (const std::invalid_argument& error) {
        return error.what();
    }

    return "";
}

// Whether Bundle::parse() turns down text, giving reason among its why.
bool refused(const std::string& text, const std::string& reason) {
    return refusal(text).find(reason) != std::string::npos;
}

// Whether a file given this content type, written in JSON, is turned down.
bool content_type_refused(const std::string& text) {
    return refused(file_recording(R"("content_type": ")" + text + "\""),
                   "\"content_type\" must be a media type");
}

} // namespace

// Reading an std::optional after ASSERT_TRUE(value.has_value()), which the
// check does not follow.
// NOLINTBEGIN(bugprone-unchecked-optional-access)

// Its parts' sizes come first: they are what a reader is sent.
TEST(BundleTest, FileSizeIsWhatIsRecorded) {
    const auto size_of = [](const std::string& fields) {
        return read<Bundle::File>(file_with(fields)).size();
    };

    EXPECT_EQ(size_of(R"(, "sizes": [3072, 1024])"), 4'096U);
    EXPECT_EQ(size_of(R"(, "metadata": {"size": 4096})"), 4'096U);
    EXPECT_FALSE(size_of("").has_value());
    EXPECT_EQ(read<Bundle::File>(R"({"contents": [], "sizes": []})").size(), 0U);
}

TEST(BundleTest, FileNeedsOnlyItsContents) {
    const auto file = read<Bundle::File>(R"({"contents": []})");

    EXPECT_TRUE(file.parts().empty());
    EXPECT_FALSE(file.sizes().has_value());
    EXPECT_FALSE(file.metadata().size.has_value());
    EXPECT_FALSE(file.metadata().whole_hash.has_value());
    EXPECT_FALSE(file.metadata().content_type.has_value());
}

TEST(BundleTest, FileHasWhatItRecords) {
    const auto file = read<Bundle::File>(file_with(
        R"(, "sizes": [3072, 1024], "metadata": {"size": 4096, "algorithm": "sha256",)"
        R"( "hash": "cccc", "content_type": "Audio/FLAC"})"));

    EXPECT_EQ(file.parts(), (Bundle::CasPaths{"sha256/aaaa", "sha1/bbbb"}));
    EXPECT_EQ(file.sizes(), (Bundle::Sizes{3072, 1024}));
    EXPECT_EQ(file.metadata().size, 4096);
    EXPECT_EQ(file.metadata().content_type, "Audio/FLAC");

    ASSERT_TRUE(file.metadata().whole_hash.has_value());
    EXPECT_EQ(file.metadata().whole_hash->algorithm, "sha256");
    EXPECT_EQ(file.metadata().whole_hash->hash, "cccc");
}

TEST(BundleTest, FileIsWrittenAsItIsRead) {
    const auto written = [](const std::string& text) {
        return read<Bundle::File>(text).to_json();
    };
    const auto recorded = file_with(
        R"(, "sizes": [3072, 1024], "metadata": {"size": 4096, "algorithm": "sha256",)"
        R"( "hash": "cccc", "content_type": "Audio/FLAC"})");

    EXPECT_EQ(written(recorded), Json::parse(recorded));
    EXPECT_EQ(written(R"({"contents": []})"), Json::parse(R"({"contents": [], "metadata": {}})"));
}

// JSON's integers are read as 64 bits with a sign.
TEST(BundleTest, FileSizeThatJsonCannotHoldIsNotWritten) {
    constexpr auto most = std::numeric_limits<std::uint64_t>::max();
    const Bundle::File file({"sha256/aaaa"}, Bundle::Sizes{most}, Bundle::Metadata{});

    EXPECT_THROW((void)file.to_json(), std::out_of_range);
}

TEST(BundleTest, HashesAreLowerCased) {
    const auto file = read<Bundle::File>(
        R"({"contents": ["SHA256/ABC", "SHA256/ABC/AES256-CBC-IV:0A/DEF", "ODD"],)"
        R"( "metadata": {"algorithm": "SHA256", "hash": "ABC"}})");

    // The cipher's name and the key are kept as written.
    EXPECT_EQ(file.parts(),
              (Bundle::CasPaths{"sha256/abc", "sha256/abc/AES256-CBC-IV:0A/DEF", "odd"}));

    ASSERT_TRUE(file.metadata().whole_hash.has_value());
    EXPECT_EQ(file.metadata().whole_hash->algorithm, "sha256");
    EXPECT_EQ(file.metadata().whole_hash->hash, "abc");
}

TEST(BundleTest, DirectoryHasItsEntries) {
    const auto directory = read<Bundle::Directory>(
        R"({"contents": {"docs/a.txt": {"contents": ["sha256/aaaa"]},)"
        R"( "docs/link": {"contents": "../b.txt"}, "docs": {"metadata": {}}, "gone": null},)"
        R"( "versions": ["sha256/aaaa"], "extensions": ["sha256/aaaa", "sha1/bbbb"]})");

    ASSERT_EQ(directory.entries.size(), 4);

    const auto& file = directory.entries.at(EntryPath::parse("docs/a.txt"));
    const auto& link = directory.entries.at(EntryPath::parse("docs/link"));
    const auto& marker = directory.entries.at(EntryPath::parse("docs"));

    ASSERT_TRUE(file.has_value());
    ASSERT_TRUE(link.has_value());
    ASSERT_TRUE(marker.has_value());
    EXPECT_EQ(std::get<Bundle::File>(*file).parts(), Bundle::CasPaths{"sha256/aaaa"});
    EXPECT_EQ(std::get<Bundle::Symlink>(*link).target(), "../b.txt");
    EXPECT_TRUE(std::holds_alternative<Bundle::DirectoryMarker>(*marker));
    EXPECT_FALSE(directory.entries.at(EntryPath::parse("gone")).has_value());
    EXPECT_EQ(directory.versions, Bundle::CasPaths{"sha256/aaaa"});
    EXPECT_EQ(directory.extensions, (Bundle::CasPaths{"sha256/aaaa", "sha1/bbbb"}));
}

TEST(BundleTest, EmptyDirectory) {
    const auto directory = read<Bundle::Directory>(R"({"contents": {}})");

    EXPECT_TRUE(directory.entries.empty());
    EXPECT_TRUE(directory.versions.empty());
    EXPECT_TRUE(directory.extensions.empty());
}

TEST(BundleTest, SymlinkAndMarker) {
    EXPECT_EQ(read<Bundle::Symlink>(R"({"contents": "../README.md"})").target(), "../README.md");
    EXPECT_NO_THROW((void)read<Bundle::DirectoryMarker>("{}"));
}

// Its contents are text, but it is no symlink.
TEST(BundleTest, SignedIsToldApart) {
    EXPECT_NO_THROW(
        (void)read<Bundle::Signed>(R"({"signature": "MEUCIQ", "contents": "{\"contents\":[]}"})"));
}

TEST(BundleTest, PasswordProtectedIsToldApart) {
    const auto sealed = "\x8f\x02" + nul() + "\xa7\xff" + nul() + "PW-SHA256-AES256-CBC";

    EXPECT_NO_THROW((void)read<Bundle::PasswordProtected>(sealed));
    // Followed by what places a drop.
    EXPECT_NO_THROW((void)read<Bundle::PasswordProtected>(sealed + nul() + "nonce"));
    EXPECT_NO_THROW((void)read<Bundle::PasswordProtected>("text" + nul() + "PW-NEW-CIPHER"));
}

TEST(BundleTest, NeitherJsonNorProtectedIsRefused) {
    const std::string reason = "must be JSON or password-protected";

    EXPECT_TRUE(refused("", reason));
    EXPECT_TRUE(refused("not json", reason));
    EXPECT_TRUE(refused(R"({"contents": [)", reason));
    EXPECT_TRUE(refused("PW-SHA256-AES256-CBC", reason));
    EXPECT_TRUE(refused("a part" + nul() + "holding a zero byte", reason));
    EXPECT_TRUE(refused("text" + nul() + "PW-SHA256-AES256-CBC" + nul() + "two" + nul() + "more",
                        reason));
    EXPECT_TRUE(refused("text" + nul() + "PK-RSAOAEP256-AES256-CBC-KEY:00", reason));
    // Not UTF-8.
    EXPECT_TRUE(refused("{\"contents\": \"\xff\"}", reason));
}

TEST(BundleTest, OtherJsonIsRefused) {
    EXPECT_TRUE(refused("[]", "must be a JSON object"));
    EXPECT_TRUE(refused("null", "must be a JSON object"));
    EXPECT_TRUE(refused(R"({"contents": null})", "\"contents\" must be"));
    EXPECT_TRUE(refused(R"({"contents": 1})", "\"contents\" must be"));
    EXPECT_TRUE(refused(R"({"contents": [1]})", "\"contents\" must be an array of strings"));
}

TEST(BundleTest, UnknownFieldsAreIgnored) {
    const auto file = read<Bundle::File>(
        R"({"contents": [], "future": [1], "metadata": {"content-type": 1, "size": 0}})");

    EXPECT_EQ(file.metadata().size, 0);
}

TEST(BundleTest, ExtendedAttributesArePassedOver) {
    EXPECT_EQ(refusal(file_recording(R"("xattrs": {"user.tag": "cmVk", "user.bad": 1})")), "");
    EXPECT_EQ(refusal(file_recording(R"("xattrs": 1)")), "");
}

TEST(BundleTest, SizesMustFitTheParts) {
    EXPECT_TRUE(refused(file_with(R"(, "sizes": [1])"), "one size for each of the 2 parts, not 1"));
    EXPECT_TRUE(refused(file_with(R"(, "sizes": [1, 2, 3])"), "one size for each"));
    EXPECT_TRUE(refused(file_with(R"(, "sizes": [1, -1])"), "non-negative integer"));
    EXPECT_TRUE(refused(file_with(R"(, "sizes": [1, 2.0])"), "non-negative integer"));
    EXPECT_TRUE(refused(file_with(R"(, "sizes": null)"), "\"sizes\" must be an array"));
    EXPECT_TRUE(refused(file_with(R"(, "sizes": [1, 2], "metadata": {"size": 4})"),
                        "add up to 3, not the file's size, 4"));
}

// Three of the largest sizes JSON can give are past what 64 bits hold.
TEST(BundleTest, SizesPastCountingAreRefused) {
    const std::string largest = "9223372036854775807";

    EXPECT_TRUE(refused(R"({"contents": ["a", "b", "c"], "sizes": [)" + largest + "," + largest
                            + "," + largest + "]}",
                        "more than a file can hold"));
}

TEST(BundleTest, MetadataOfAnotherTypeIsRefused) {
    EXPECT_TRUE(refused(file_with(R"(, "metadata": null)"), "\"metadata\" must be an object"));
    EXPECT_TRUE(refused(file_recording(R"("size": -1)"), "\"size\" must be"));
    EXPECT_TRUE(refused(file_recording(R"("size": true)"), "\"size\" must be"));
    EXPECT_TRUE(refused(file_recording(R"("size": "4096")"), "\"size\" must be"));
    EXPECT_TRUE(refused(file_recording(R"("algorithm": 1)"), "\"algorithm\" must be a string"));
    EXPECT_TRUE(refused(file_recording(R"("algorithm": "sha256")"), "given together"));
    EXPECT_TRUE(refused(file_recording(R"("hash": "abc")"), "given together"));
    EXPECT_TRUE(refused(file_recording(R"("content_type": null)"), "must be a string"));
}

TEST(BundleTest, ContentTypeIsAMediaType) {
    EXPECT_EQ(content_type("audio/flac"), "audio/flac");
    EXPECT_EQ(content_type("text/html; charset=utf-8"), "text/html; charset=utf-8");
    EXPECT_EQ(content_type("text/html;a=b ;c=d;"), "text/html;a=b ;c=d;");
    EXPECT_EQ(content_type(R"(a/b; c=\"d \\\" ;e\")"), R"(a/b; c="d \" ;e")");
    EXPECT_EQ(content_type(R"(a/b; c=\"\")"), R"(a/b; c="")");
}

TEST(BundleTest, ContentTypeThatIsNoMediaTypeIsRefused) {
    EXPECT_TRUE(content_type_refused(""));
    EXPECT_TRUE(content_type_refused("audio"));
    EXPECT_TRUE(content_type_refused("audio/"));
    EXPECT_TRUE(content_type_refused("/flac"));
    EXPECT_TRUE(content_type_refused("audio/flac "));
    EXPECT_TRUE(content_type_refused("audio/flac x"));
    EXPECT_TRUE(content_type_refused("audio/fl\u00e4c"));
    EXPECT_TRUE(content_type_refused(R"(audio/flac\r\nX: y)"));
    EXPECT_TRUE(content_type_refused("a/b; c"));
    EXPECT_TRUE(content_type_refused("a/b; c="));
    EXPECT_TRUE(content_type_refused(R"(a/b; c=\")"));
    EXPECT_TRUE(content_type_refused(R"(a/b; c=\"d)"));
    EXPECT_TRUE(content_type_refused(R"(a/b; c=\"d\\)"));
    EXPECT_TRUE(content_type_refused(R"(a/b; c=\"d\n\")"));
}

TEST(BundleTest, SymlinkTargetIsRelative) {
    const std::string reason = "target must be a relative path";

    EXPECT_TRUE(refused(R"({"contents": ""})", reason));
    EXPECT_TRUE(refused(R"({"contents": "/etc/passwd"})", reason));
    EXPECT_TRUE(refused(R"({"contents": "a\u0000b"})", reason));
}

TEST(BundleTest, RefusedEntryIsNamed) {
    EXPECT_TRUE(refused(R"({"contents": {"a": 1}})", "Entry \"a\": A directory entry must be"));
    EXPECT_TRUE(refused(R"({"contents": {"a": {"signature": ""}}})", "Entry \"a\": A directory"));
    EXPECT_TRUE(refused(R"({"contents": {"a": {"contents": {}}}})", "itself be a directory"));
    EXPECT_TRUE(refused(R"({"contents": {"a": {"contents": 1}}})", "Entry \"a\": \"contents\""));
    EXPECT_TRUE(refused(R"({"contents": {"a/../b": {}}})", ": a/../b"));
}

TEST(BundleTest, DirectoryPathsMustBeStrings) {
    EXPECT_TRUE(refused(R"({"contents": {}, "versions": "a"})", "\"versions\" must be an array"));
    EXPECT_TRUE(refused(R"({"contents": {}, "extensions": [1]})", "\"extensions\" must be"));
    EXPECT_TRUE(refused(R"({"contents": {}, "extensions": null})", "\"extensions\" must be"));
}

// The rules hold however a file is made.
TEST(BundleTest, FileChecksItsOwnValues) {
    constexpr std::uint64_t size = 5;
    Bundle::Metadata metadata;
    metadata.size = size;

    EXPECT_NO_THROW(Bundle::File({"sha256/aaaa"}, Bundle::Sizes{size}, metadata));
    EXPECT_THROW(Bundle::File({"sha256/aaaa"}, Bundle::Sizes{size + 1}, metadata),
                 std::invalid_argument);
}

// NOLINTEND(bugprone-unchecked-optional-access)
