#include <gtest/gtest.h>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "backup/ExpandedBackups.hpp"
#include "bundle/Bundle.hpp"
#include "bundle/EntryPath.hpp"
#include "bundle/ExpandedBundle.hpp"
#include "bundle/Layers.hpp"
#include "bundle/Protection.hpp"
#include "bundle/Reader.hpp"
#include "identity/BackupSecret.hpp"
#include "io/tests/Fixtures.hpp"
#include "storage/Identifier.hpp"
#include "storage/tests/Fixtures.hpp"
#include "types/Converter.hpp"

using backup::ExpandedBackups;
using bundle::Bundle;
using bundle::EntryPath;
using bundle::ExpandedBundle;
using bundle::Layers;
using bundle::Protection;
using bundle::Reader;
using fixtures::is_logged_by;
using fixtures::names_in;
using fixtures::read_file;
using fixtures::ScratchDirectory;
using fixtures::write_file;
using identity::BackupSecret;
using std::invalid_argument;
using std::make_shared;
using std::runtime_error;
using std::string;
using std::string_view;
using std::vector;
using std::filesystem::create_directories;
using std::filesystem::exists;
using std::filesystem::path;
using storage::Identifier;
using testing::Test;
using types::Converter;

namespace {

constexpr auto hash_digits = 64;
constexpr auto job_id = "0123456789abcdef";

// What the Python node's ExpandedBackups.save() writes for expanded('a'), with
// the secret of these tests.
constexpr string_view python_file_hex =
    "b3def71a5e0b1961e079d7cde1d27edba72ede331d7b77174630937acccfe89e"
    "6fac5b8e673c3bd9851a8d90d62aad6c0e08497bf63fcaf3590350f6f017c507"
    "1bfb9b306d5e2c244b1a5c53a7d15863740290bc32ce4378c15b7894db009573"
    "4751ed36d583eb9d76ddfb9b3aba2973845b40eeb91ed1c7c84e8704288ba89b"
    "0050572d5348413235362d4145533235362d434243";

string secret_bytes() {
    return string(BackupSecret::size, 's');
}

// A path naming content whose hash is digit over and over.
string cas_path(char digit) {
    return "sha256/" + string(hash_digits, digit);
}

// A bundle whose hash is digit over and over, a layer over another.
ExpandedBundle expanded(char digit) {
    Layers::Entries entries;

    entries.emplace(EntryPath::parse("about"), Bundle::Symlink("pages/about.html"));

    return {Reader::parse_name(cas_path(digit)), std::move(entries),
            ExpandedBundle::Layering{{cas_path('b')}, 4}};
}

// Each test has a data directory, with a backup secret in it.
class ExpandedBackupsTest : public Test {
protected:
    void SetUp() override {
        write_file(data_dir() / "backup_secret", secret_bytes());
    }

    [[nodiscard]] const path& data_dir() const {
        return m_scratch.path();
    }

    [[nodiscard]] const ExpandedBackups& backups() const {
        return m_backups;
    }

    // Puts contents where the job's bundle is kept.
    void write_kept(string_view contents) const {
        create_directories(data_dir() / "backup_jobs");
        write_file(m_backups.file(job_id), contents);
    }

    // Whether load() gives the bundle whose hash is digit over and over, as
    // expanded() made it.
    [[nodiscard]] bool keeps(char digit) const {
        const auto kept = m_backups.load(job_id, Identifier::parse(cas_path(digit)));

        return kept && kept->to_json().to_string() == expanded(digit).to_json().to_string();
    }

    // Whether load() gives nothing, and logs text and the file's name.
    [[nodiscard]] bool passed_over(const string& text) const {
        const auto line = text + m_backups.file(job_id).string();
        bool is_kept = true;
        const auto is_logged = is_logged_by([&] { is_kept = keeps('a'); }, line);

        return is_logged && !is_kept;
    }

private:
    ScratchDirectory m_scratch;
    ExpandedBackups m_backups{m_scratch.path(), make_shared<BackupSecret>(m_scratch.path())};
};

} // namespace

TEST_F(ExpandedBackupsTest, NeedsASecret) {
    EXPECT_THROW(ExpandedBackups(data_dir(), nullptr), invalid_argument);
}

TEST_F(ExpandedBackupsTest, NamesEachFileByItsJob) {
    EXPECT_EQ(backups().file(job_id), data_dir() / "backup_jobs" / job_id);
}

TEST_F(ExpandedBackupsTest, GivesBackWhatIsSaved) {
    backups().save(job_id, expanded('a'));

    EXPECT_TRUE(keeps('a'));
}

TEST_F(ExpandedBackupsTest, ReadsWhatThePythonNodeWrites) {
    write_kept(Converter::text_of(Converter::bytes_of_hex(python_file_hex)));

    EXPECT_TRUE(keeps('a'));
}

// Opened as the Python node opens it, so that it can be read there too.
TEST_F(ExpandedBackupsTest, ProtectsWhatIsSavedWithTheSecret) {
    constexpr auto limit = 1024;

    backups().save(job_id, expanded('a'));

    const auto held = read_file(backups().file(job_id));
    const auto secret = secret_bytes();

    EXPECT_EQ(held.find("about"), string::npos);
    EXPECT_EQ(Protection::parse(held).open({"", secret}, limit),
              expanded('a').to_json().to_string());
}

TEST_F(ExpandedBackupsTest, ReplacesTheOneBefore) {
    backups().save(job_id, expanded('c'));
    backups().save(job_id, expanded('a'));

    EXPECT_TRUE(keeps('a'));
    EXPECT_EQ(names_in(data_dir() / "backup_jobs"), vector<string>{job_id});
}

TEST_F(ExpandedBackupsTest, KeepsEachJobApart) {
    backups().save(job_id, expanded('a'));
    backups().save("fedcba9876543210", expanded('c'));

    EXPECT_TRUE(keeps('a'));
}

// A job not backed up yet keeps none.
TEST_F(ExpandedBackupsTest, LogsNothingWhenNothingIsKept) {
    bool is_kept = true;

    EXPECT_FALSE(is_logged_by([&] { is_kept = keeps('a'); }, job_id));
    EXPECT_FALSE(is_kept);
}

TEST_F(ExpandedBackupsTest, PassesOverAnotherBundle) {
    backups().save(job_id, expanded('c'));

    EXPECT_TRUE(passed_over("Passing over " + cas_path('c') + " which is not the latest backup "
                            + cas_path('a') + " in "));
}

TEST_F(ExpandedBackupsTest, PassesOverWhatTheSecretDoesNotOpen) {
    const auto text = expanded('a').to_json().to_string();

    for (const auto& held : {
             string(),
             string("a movie"),
             text,
             Protection::protect(text, "another secret"),
             Protection::protect("a movie", secret_bytes()),
             Protection::protect("{}", secret_bytes()),
             Protection::protect("{\"bundle\": \"\xff\"}", secret_bytes()),
         }) {
        write_kept(held);

        EXPECT_TRUE(passed_over("not a bundle kept with the backup secret in ")) << held;
        EXPECT_EQ(read_file(backups().file(job_id)), held);
    }
}

TEST_F(ExpandedBackupsTest, PassesOverWhatCannotBeRead) {
    create_directories(backups().file(job_id));

    EXPECT_TRUE(passed_over("Cannot read a directory as a file: "));
}

TEST_F(ExpandedBackupsTest, CannotLookWhereTheDirectoryIsAFile) {
    write_file(data_dir() / "backup_jobs", "");

    EXPECT_FALSE(keeps('a'));
    EXPECT_THROW(backups().save(job_id, expanded('a')), runtime_error);
}

// The bundle could not be read back without it either.
TEST_F(ExpandedBackupsTest, NeedsTheSecretToBeUsable) {
    backups().save(job_id, expanded('a'));
    write_file(data_dir() / "backup_secret", "short");

    const ExpandedBackups reopened(data_dir(), make_shared<BackupSecret>(data_dir()));

    EXPECT_THROW((void)reopened.load(job_id, Identifier::parse(cas_path('a'))), invalid_argument);
    EXPECT_THROW(reopened.save(job_id, expanded('a')), invalid_argument);
}

TEST_F(ExpandedBackupsTest, RemovesWhatAJobKeeps) {
    backups().save(job_id, expanded('a'));
    ASSERT_TRUE(exists(backups().file(job_id)));
    backups().remove(job_id);

    EXPECT_FALSE(exists(backups().file(job_id)));
    EXPECT_FALSE(is_logged_by([&] { backups().remove(job_id); }, job_id));
}

TEST_F(ExpandedBackupsTest, LeavesWhatCannotBeRemoved) {
    create_directories(backups().file(job_id) / "within");

    EXPECT_TRUE(is_logged_by([&] { backups().remove(job_id); },
                             "Cannot remove " + backups().file(job_id).string()));
    EXPECT_TRUE(exists(backups().file(job_id)));
}
