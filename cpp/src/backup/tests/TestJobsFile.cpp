#include <gtest/gtest.h>
#include <chrono>
#include <filesystem>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

#include "backup/JobsFile.hpp"
#include "io/tests/Fixtures.hpp"
#include "protocol/BackupRequest.hpp"
#include "protocol/LocalPath.hpp"
#include "storage/Identifier.hpp"
#include "storage/tests/Fixtures.hpp"

using backup::JobsFile;
using fixtures::names_in;
using fixtures::read_file;
using fixtures::ScratchDirectory;
using fixtures::write_file;
using protocol::BackupRequest;
using protocol::LocalPath;
using std::invalid_argument;
using std::nullopt;
using std::runtime_error;
using std::string;
using std::string_view;
using std::chrono::microseconds;
using std::chrono::minutes;
using std::filesystem::create_directory;
using std::filesystem::exists;
using storage::Identifier;
using testing::Test;

namespace {

// As the Python node writes it, but for the order of each object's members.
constexpr string_view python_file = R"({
  "jobs": [
    {
      "directory": "/home/me/Am\u00e9lie",
      "interval_seconds": null,
      "latest": null
    },
    {
      "directory": "/home/me/Pictures",
      "interval_seconds": 900.0,
      "latest": {
        "bundle": "sha256/e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
        "entries_digest": "abc123",
        "layering": {
          "extensions": 3,
          "layers": 2
        },
        "made_at": 1789000000.25,
        "skipped": 4
      }
    }
  ]
}
)";

// Of the job in it for Pictures.
constexpr auto backed_up_id = "7a85694611102783";

constexpr microseconds made_at(1'789'000'000'250'000);
constexpr microseconds precisely_made_at(1'789'000'000'123'457);

JobsFile::Job job_of(string_view directory) {
    return {BackupRequest(LocalPath::parse(directory)), nullopt};
}

JobsFile::Latest latest_backup() {
    return {Identifier::of({}), JobsFile::Time(made_at), "abc123", 4, JobsFile::Layering{2, 3}};
}

// A file's jobs, one of them last backed up as given.
JobsFile::Jobs two_jobs(const JobsFile::Latest& latest = latest_backup()) {
    const auto first = job_of("/home/me/Pictures");
    const auto second = job_of("/home/me/Am\u00e9lie");
    const BackupRequest often(first.request.directory(), minutes(15));

    return {
        {often.job_id(), {often, latest}},
        {second.request.job_id(), second},
    };
}

// The latest backup of the one job of two_jobs() that has one, or an empty
// one.
JobsFile::Latest latest_in(const JobsFile::Jobs& jobs) {
    return jobs.at(backed_up_id).latest.value_or(JobsFile::Latest{});
}

// A file whose one job has this in place of its latest backup.
string with_latest(const string& latest) {
    return R"({"jobs": [{"directory": "/home/me", "latest": )" + latest + "}]}";
}

// A latest backup whose members are these, after its bundle and its digest.
string latest_with(const string& members) {
    return with_latest(R"({"bundle": ")" + Identifier::of({}).to_string()
                       + R"(", "entries_digest": "abc", )" + members + "}");
}

class JobsFileTest : public Test {
protected:
    [[nodiscard]] const JobsFile& jobs() const {
        return m_jobs;
    }

    // Why the file is refused with text in it, or "" when it is not.
    [[nodiscard]] string refusal_of(string_view text) const {
        write_file(m_jobs.file(), text);

        try {
            (void)m_jobs.load();
        } catch (const JobsFile::Unreadable& error) {
            return error.what();
        }

        return "";
    }

private:
    ScratchDirectory m_scratch;
    JobsFile m_jobs{m_scratch.path()};
};

} // namespace

TEST_F(JobsFileTest, FileIsInTheDataDirectory) {
    EXPECT_EQ(JobsFile("/data").file(), "/data/backup_jobs.json");
}

TEST_F(JobsFileTest, NoFileIsNoJobs) {
    EXPECT_TRUE(jobs().load().empty());
}

TEST_F(JobsFileTest, FileIsWrittenAsThePythonNodeReadsIt) {
    jobs().save(two_jobs());

    EXPECT_EQ(read_file(jobs().file()), python_file);
}

TEST_F(JobsFileTest, JobsAreReadById) {
    write_file(jobs().file(), python_file);

    const auto read = jobs().load();
    const auto& request = read.at(backed_up_id).request;
    const auto latest = latest_in(read);
    const auto layering = latest.layering.value_or(JobsFile::Layering{});

    ASSERT_EQ(read.size(), 2U);
    EXPECT_EQ(request.directory().to_string(), "/home/me/Pictures");
    EXPECT_EQ(request.interval_ms(), minutes(15));
    EXPECT_EQ(latest.bundle, Identifier::of({}));
    EXPECT_EQ(latest.made_at, JobsFile::Time(made_at));
    EXPECT_EQ(latest.entries_digest, "abc123");
    EXPECT_EQ(latest.skipped_count, 4U);
    EXPECT_EQ(layering.layer_count, 2U);
    EXPECT_EQ(layering.extension_count, 3U);
}

TEST_F(JobsFileTest, JobNeverBackedUpHasNoLatestBackup) {
    const auto job = job_of("/home/me/Am\u00e9lie");

    write_file(jobs().file(), python_file);

    const auto read = jobs().load().at(job.request.job_id());

    EXPECT_EQ(read.request.interval_ms(), nullopt);
    EXPECT_FALSE(read.latest);
}

TEST_F(JobsFileTest, TimeIsKeptToTheMicrosecond) {
    auto latest = latest_backup();

    latest.made_at = JobsFile::Time(precisely_made_at);
    jobs().save(two_jobs(latest));

    EXPECT_EQ(latest_in(jobs().load()).made_at, latest.made_at);
}

// As in a file from before layers were written.
TEST_F(JobsFileTest, LayeringMayBeUnknown) {
    for (const auto* const members :
         {
             R"("made_at": 5, "skipped": 0, "fingerprint": "old")",
             R"("made_at": 5, "skipped": 0, "layering": null)",
         }) {
        EXPECT_EQ(refusal_of(latest_with(members)), "");

        const auto latest = jobs().load().begin()->second.latest;

        EXPECT_TRUE(latest && !latest->layering) << members;
    }
}

TEST_F(JobsFileTest, SavingReplacesEveryJob) {
    const auto job = job_of("/home/you");

    jobs().save(two_jobs());
    jobs().save({{job.request.job_id(), job}});

    const auto read = jobs().load();

    ASSERT_EQ(read.size(), 1U);
    EXPECT_EQ(read.begin()->second.request.directory().to_string(), "/home/you");
    EXPECT_EQ(names_in(jobs().file().parent_path()).size(), 1U);
}

TEST_F(JobsFileTest, EveryJobMayBeRemoved) {
    jobs().save(two_jobs());
    jobs().save({});

    EXPECT_TRUE(jobs().load().empty());
}

TEST_F(JobsFileTest, FileThatHoldsNoJobsIsRefused) {
    for (const auto* const text :
         {
             "",
             "{",
             "[]",
             "{}",
             R"({"jobs": {}})",
             R"({"jobs": null})",
             R"({"jobs": [7]})",
             R"({"jobs": [{}]})",
             R"({"jobs": [{"directory": "Pictures"}]})",
             R"({"jobs": [{"directory": "/home/me", "interval_seconds": 0}]})",
             "{\"jobs\": [{\"directory\": \"/home/\xff\"}]}",
         }) {
        EXPECT_NE(refusal_of(text).find(jobs().file().string()), string::npos) << text;
    }
}

TEST_F(JobsFileTest, LatestBackupThatCannotBeUsedIsRefused) {
    EXPECT_EQ(refusal_of(latest_with(R"("made_at": 5, "skipped": 0)")), "");

    for (const auto* const latest :
         {
             "7",
             "{}",
             R"({"bundle": "sha256/12", "entries_digest": "", "made_at": 5, "skipped": 0})",
             R"({"bundle": 7, "entries_digest": "", "made_at": 5, "skipped": 0})",
         }) {
        EXPECT_NE(refusal_of(with_latest(latest)), "") << latest;
    }

    for (const auto* const members :
         {
             R"("skipped": 0)",
             R"("made_at": "5", "skipped": 0)",
             R"("made_at": 1e300, "skipped": 0)",
             R"("made_at": -1e300, "skipped": 0)",
             R"("made_at": 5)",
             R"("made_at": 5, "skipped": -1)",
             R"("made_at": 5, "skipped": 0.5)",
             R"("made_at": 5, "skipped": 0, "layering": 7)",
             R"("made_at": 5, "skipped": 0, "layering": {"layers": 1})",
             R"("made_at": 5, "skipped": 0, "layering": {"layers": 2, "extensions": 1})",
             R"("made_at": 5, "skipped": 0, "layering": {"layers": -1, "extensions": 1})",
         }) {
        EXPECT_NE(refusal_of(latest_with(members)), "") << members;
    }
}

// Keeping only one would lose the bundle of the other.
TEST_F(JobsFileTest, TwoJobsForOneFolderAreRefused) {
    EXPECT_NE(refusal_of(R"({"jobs": [{"directory": "/home/me"}, {"directory": "/home/me/"}]})"),
              "");
}

TEST_F(JobsFileTest, FileThatCannotBeReadIsRefused) {
    create_directory(jobs().file());

    EXPECT_THROW((void)jobs().load(), JobsFile::Unreadable);
}

TEST_F(JobsFileTest, FileThatCannotBeReadIsNeverSavedOver) {
    write_file(jobs().file(), "damaged");

    EXPECT_THROW(jobs().save(two_jobs()), JobsFile::Unreadable);
    EXPECT_EQ(read_file(jobs().file()), "damaged");
}

TEST_F(JobsFileTest, JobsThatCouldNotBeReadBackAreNotSaved) {
    auto unusable = latest_backup();

    unusable.layering = JobsFile::Layering{2, 1};
    jobs().save(two_jobs());

    EXPECT_THROW(jobs().save(two_jobs(unusable)), invalid_argument);
    EXPECT_EQ(read_file(jobs().file()), python_file);
}

TEST_F(JobsFileTest, TwoJobsForOneFolderAreNotSaved) {
    const auto job = job_of("/home/me");

    EXPECT_THROW(jobs().save({{"first", job}, {"second", job}}), invalid_argument);
    EXPECT_FALSE(exists(jobs().file()));
}

TEST_F(JobsFileTest, FileThatCannotBeWrittenIsAnError) {
    write_file(jobs().file().parent_path() / "file", "");

    EXPECT_THROW(JobsFile(jobs().file().parent_path() / "file").save(two_jobs()), runtime_error);
}
