#include <gtest/gtest.h>
#include <filesystem>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>

#include <sys/stat.h>

#include "backup/BuildRecord.hpp"
#include "bundle/Bundle.hpp"
#include "bundle/EntryPath.hpp"
#include "bundle/ExpandedBundle.hpp"
#include "bundle/Layers.hpp"
#include "bundle/Reader.hpp"
#include "io/tests/Fixtures.hpp"
#include "storage/tests/Fixtures.hpp"
#include "types/Json.hpp"

using backup::BuildRecord;
using bundle::Bundle;
using bundle::EntryPath;
using bundle::ExpandedBundle;
using bundle::Layers;
using bundle::Reader;
using fixtures::names_in;
using fixtures::read_file;
using fixtures::ScratchDirectory;
using fixtures::write_file;
using std::invalid_argument;
using std::nullopt;
using std::runtime_error;
using std::string;
using std::filesystem::create_directory;
using std::filesystem::create_symlink;
using std::filesystem::path;
using std::filesystem::perms;
using std::filesystem::status;
using testing::Test;
using types::Json;

namespace {

constexpr auto hash_digits = 64;

// What the Python node's BuildRecord.save() writes for record(true), its members
// sorted.
constexpr auto python_text = R"({
  "beneath": [
    "sha256/bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb"
  ],
  "bundle": "sha256/aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
  "contents": {
    "about": {
      "contents": "pages/about.html"
    }
  },
  "layering": {
    "extensions": 4,
    "layers": 1
  },
  "protected": true
}
)";

// A path naming content whose hash is digit over and over.
string cas_path(char digit) {
    return "sha256/" + string(hash_digits, digit);
}

BuildRecord record(bool is_protected) {
    Layers::Entries entries;

    entries.emplace(EntryPath::parse("about"), Bundle::Symlink("pages/about.html"));

    return {ExpandedBundle(Reader::parse_name(cas_path('a')), std::move(entries),
                           ExpandedBundle::Layering{{cas_path('b')}, 4}),
            is_protected};
}

// python_text with value at key.
Json python_json_with(const string& key, Json value) {
    auto json = Json::parse(python_text);

    json[key] = std::move(value);
    return json;
}

// As a Python node wrote it before it kept bundles expanded.
Json earlier_json(const Json& layering) {
    return Json::Object{{"bundle", cas_path('a')}, {"layering", layering}};
}

string name_in(const BuildRecord& read) {
    return Reader::identifier_of(read.name()).to_string();
}

// The bundle a record keeps expanded, which it must.
ExpandedBundle expanded_in(const BuildRecord& read) {
    const auto& expanded = read.expanded();

    if (!expanded) {
        throw runtime_error("The record keeps no entries");
    }

    return *expanded;
}

// Whether parse() turns value down.
bool refused(const Json& value) {
    try {
        (void)BuildRecord::parse(value.to_string());
    } catch (const invalid_argument&) {
        return true;
    }

    return false;
}

class BuildRecordTest : public Test {
protected:
    [[nodiscard]] path file() const {
        return m_scratch.path() / "site.bundle";
    }

    // The record at file(), which there must be.
    [[nodiscard]] BuildRecord loaded() const {
        auto read = BuildRecord::load(file());

        if (!read) {
            throw runtime_error("There is no record");
        }

        return *std::move(read);
    }

    // Whether load() turns down what is at file(), naming it.
    [[nodiscard]] bool unusable() const {
        try {
            (void)BuildRecord::load(file());
        } catch (const BuildRecord::Unreadable& error) {
            return string(error.what()).find(file().string()) != string::npos;
        }

        return false;
    }

    [[nodiscard]] const path& scratch() const {
        return m_scratch.path();
    }

private:
    ScratchDirectory m_scratch;
};

} // namespace

TEST_F(BuildRecordTest, IsBesideTheFolder) {
    EXPECT_EQ(BuildRecord::file_beside("/home/me/site"), path("/home/me/site.bundle"));
    EXPECT_EQ(BuildRecord::file_beside("/home/me/site/"), path("/home/me/site.bundle"));
    EXPECT_EQ(BuildRecord::file_beside("/home/me/site.old"), path("/home/me/site.old.bundle"));
}

TEST_F(BuildRecordTest, IsNowhereForTheRoot) {
    EXPECT_EQ(BuildRecord::file_beside("/"), nullopt);
}

TEST_F(BuildRecordTest, WritesWhatThePythonNodeDoes) {
    record(true).save(file());

    EXPECT_EQ(read_file(file()), python_text);
}

TEST_F(BuildRecordTest, ReadsWhatThePythonNodeWrites) {
    write_file(file(), python_text);

    const auto read = loaded();

    EXPECT_EQ(name_in(read), cas_path('a'));
    EXPECT_EQ(expanded_in(read).entries(), expanded_in(record(true)).entries());
    EXPECT_EQ(expanded_in(read).layering(), expanded_in(record(true)).layering());
    EXPECT_TRUE(read.is_protected());
}

TEST_F(BuildRecordTest, SaysWhetherTheBundleIsProtected) {
    record(false).save(file());

    const auto read = loaded();

    EXPECT_FALSE(read.is_protected());
}

TEST_F(BuildRecordTest, ReplacesTheRecordBefore) {
    record(false).save(file());
    record(true).save(file());

    EXPECT_EQ(read_file(file()), python_text);
    EXPECT_EQ(names_in(scratch()).size(), 1);
}

// It holds the names and the keys of what a password protects.
TEST_F(BuildRecordTest, IsForItsOwnerAlone) {
    write_file(file(), python_text);
    record(true).save(file());

    EXPECT_EQ(status(file()).permissions(), perms::owner_read | perms::owner_write);
}

TEST_F(BuildRecordTest, IsNoneWhereThereIsNothing) {
    EXPECT_FALSE(BuildRecord::load(file()));
}

TEST_F(BuildRecordTest, ReadsOneFromBeforeBundlesWereKeptExpanded) {
    write_file(file(), earlier_json({{"layers", 1}, {"extensions", 4}}).to_file_text());

    const auto read = loaded();

    EXPECT_EQ(name_in(read), cas_path('a'));
    EXPECT_FALSE(read.expanded());
    EXPECT_FALSE(read.is_protected());
}

TEST_F(BuildRecordTest, ReadsOneFromBeforeLayersWereWritten) {
    const auto named_only = BuildRecord::parse(R"({"bundle":")" + cas_path('a') + "\"}");

    EXPECT_EQ(name_in(named_only), cas_path('a'));
    EXPECT_FALSE(refused(earlier_json(Json())));
}

TEST_F(BuildRecordTest, WritesOneFromBeforeAsOneFromBefore) {
    const auto json = earlier_json({{"layers", 1}, {"extensions", 4}});
    const auto read = BuildRecord::parse(json.to_string());
    const auto again = BuildRecord::parse(read.to_json().to_string());

    EXPECT_EQ(name_in(again), cas_path('a'));
    EXPECT_FALSE(again.expanded());
}

TEST_F(BuildRecordTest, RefusesWhatIsNotARecord) {
    EXPECT_TRUE(refused(Json()));
    EXPECT_TRUE(refused(Json::Array{cas_path('a')}));
    EXPECT_TRUE(refused(Json::Object{}));
    EXPECT_TRUE(refused(Json::Object{{"bundle", 1}}));
    EXPECT_TRUE(refused(Json::Object{{"bundle", "site"}}));
    EXPECT_TRUE(refused(python_json_with("bundle", "site")));
    EXPECT_TRUE(refused(python_json_with("contents", 1)));
    EXPECT_TRUE(refused(python_json_with("protected", Json())));
    EXPECT_TRUE(refused(python_json_with("protected", 1)));
}

TEST_F(BuildRecordTest, RefusesOneFromBeforeWithNoSuchLayering) {
    EXPECT_TRUE(refused(earlier_json(1)));
    EXPECT_TRUE(refused(earlier_json({{"layers", 1}})));
    EXPECT_TRUE(refused(earlier_json({{"layers", -1}, {"extensions", 1}})));
    EXPECT_TRUE(refused(earlier_json({{"layers", 2}, {"extensions", 1}})));
}

TEST_F(BuildRecordTest, CannotUseAFileThatIsNotARecord) {
    for (const string text : {"", "a movie", "{}", "{\"bundle\": \"\xff\"}"}) {
        write_file(file(), text);

        EXPECT_TRUE(unusable()) << text;
        EXPECT_EQ(read_file(file()), text);
    }
}

TEST_F(BuildRecordTest, CannotUseWhatIsNotAFile) {
    create_directory(file());

    EXPECT_TRUE(unusable());
}

// Saving would replace the symlink.
TEST_F(BuildRecordTest, CannotUseASymlinkToNothing) {
    create_symlink("nowhere", file());

    EXPECT_TRUE(unusable());
}

TEST_F(BuildRecordTest, CannotBeWrittenWhereADirectoryIs) {
    create_directory(file());

    EXPECT_THROW(record(true).save(file()), runtime_error);
}

// Opening it would wait for something to write to it.
TEST_F(BuildRecordTest, CannotUseAFifo) {
    constexpr mode_t owner_only = 0600;

    ASSERT_EQ(::mkfifo(file().c_str(), owner_only), 0);
    EXPECT_TRUE(unusable());
}
