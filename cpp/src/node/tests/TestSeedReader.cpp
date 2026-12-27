#include <gtest/gtest.h>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <string_view>

#include "io/tests/Fixtures.hpp"
#include "node/SeedReader.hpp"
#include "node/SettingsFile.hpp"
#include "node/SettingsReader.hpp"
#include "storage/tests/Fixtures.hpp"

using fixtures::hello_hash;
using fixtures::ScratchDirectory;
using fixtures::write_file;
using node::SeedReader;
using node::SettingsFile;
using node::SettingsReader;
using std::invalid_argument;
using std::string;
using std::string_view;
using std::filesystem::path;

namespace {

// A node id, as text.
string id_text() {
    return string("sha256/") + hello_hash;
}

// The node id of seed, as text, or nothing if it has none.
string id_of(const SeedReader::Seed& seed) {
    return seed.node_id ? seed.node_id->to_string() : "";
}

// The settings of a file that gives nothing but peers.seed_file, as file.
SettingsReader settings_naming(const path& file) {
    return SettingsReader(
        SettingsFile::parse("peers:\n  seed_file: '" + file.string() + "'\n"));
}

// What is said of given, as the command line gives it, when it is turned
// down, or nothing if it is not.
string option_refusal(const string& given) {
    SettingsReader settings{SettingsFile()};

    try {
        (void)SeedReader::read(settings, {given});
    } catch (const invalid_argument& error) {
        return error.what();
    }

    return "";
}

// What is said of the seed file at file when it is turned down, or nothing if
// it is not.
string file_refusal(const path& file) {
    auto settings = settings_naming(file);

    try {
        (void)SeedReader::read(settings, {});
    } catch (const invalid_argument& error) {
        return error.what();
    }

    return "";
}

// What is said of a seed file that holds text.
string text_refusal(string_view text) {
    const ScratchDirectory scratch;
    const auto file = scratch.path() / "seeds.json";

    write_file(file, text);
    return file_refusal(file);
}

} // namespace

// The setting is asked for all the same, so that it is known to be used.
TEST(SeedReaderTest, NoneAreNamed) {
    SettingsReader settings{SettingsFile()};

    EXPECT_TRUE(SeedReader::read(settings, {}).empty());
    EXPECT_TRUE(settings.is_used("peers.seed_file"));
}

TEST(SeedReaderTest, ReadsThoseOfTheCommandLineInOrder) {
    SettingsReader settings{SettingsFile()};
    const auto seeds =
        SeedReader::read(settings, {"http://b.example:8080=" + id_text(), "HTTP://a.example"});

    ASSERT_EQ(seeds.size(), 2U);
    EXPECT_EQ(seeds.at(0).endpoint, "http://b.example:8080");
    EXPECT_EQ(id_of(seeds.at(0)), id_text());
    EXPECT_EQ(seeds.at(1).endpoint, "HTTP://a.example");
    EXPECT_EQ(id_of(seeds.at(1)), "");
}

TEST(SeedReaderTest, ReadsThoseOfTheSeedFileAfterThem) {
    const ScratchDirectory scratch;
    const auto file = scratch.path() / "seeds.json";
    auto settings = settings_naming(file);

    write_file(file, R"({"nodes": {"http://a.example": null, "http://b.example": ")" + id_text()
                         + R"("}})");

    const auto seeds = SeedReader::read(settings, {"http://c.example"});

    ASSERT_EQ(seeds.size(), 3U);
    EXPECT_EQ(seeds.at(0).endpoint, "http://c.example");
    EXPECT_EQ(seeds.at(1).endpoint, "http://a.example");
    EXPECT_EQ(id_of(seeds.at(1)), "");
    EXPECT_EQ(seeds.at(2).endpoint, "http://b.example");
    EXPECT_EQ(id_of(seeds.at(2)), id_text());
}

TEST(SeedReaderTest, RefusesOptionsThatNameNoSeed) {
    for (const auto* const endpoint : {"ftp://a.example", "a.example:80", "http://", ""}) {
        EXPECT_EQ(option_refusal(endpoint),
                  "--seed: '" + string(endpoint) + "' is not an http endpoint");
    }

    EXPECT_EQ(option_refusal("http://a.example=sha256/abc"),
              "--seed: 'sha256/abc' is not a node id");
    EXPECT_EQ(option_refusal("http://a.example="), "--seed: '' is not a node id");
}

TEST(SeedReaderTest, RefusesSeedFilesItCannotRead) {
    const ScratchDirectory scratch;
    const auto missing = scratch.path() / "missing.json";

    EXPECT_EQ(file_refusal(""), "peers.seed_file: must not be empty");
    EXPECT_EQ(file_refusal(missing), "peers.seed_file: cannot read " + missing.string());
    EXPECT_NE(text_refusal("{").find(" is not JSON: "), string::npos);
}

TEST(SeedReaderTest, RefusesSeedFilesThatAreNotNodeLists) {
    for (const auto* const text : {"[]", "{}", R"({"nodes": []})"}) {
        EXPECT_NE(text_refusal(text).find(" does not name its nodes as a node list does"),
                  string::npos)
            << text;
    }

    EXPECT_EQ(text_refusal(R"({"nodes": {"ftp://a.example": null}})"),
              "peers.seed_file: 'ftp://a.example' is not an http endpoint");
    EXPECT_EQ(text_refusal(R"({"nodes": {"http://a.example": "sha256/abc"}})"),
              "peers.seed_file: 'sha256/abc' is not a node id");
    EXPECT_EQ(text_refusal(R"({"nodes": {"http://a.example": 1}})"),
              "peers.seed_file: the node id of 'http://a.example' is neither text nor null");
}
