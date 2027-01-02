#include <gtest/gtest.h>
#include <algorithm>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "backup/ExpandedBackups.hpp"
#include "backup/JobsFile.hpp"
#include "backup/Schedule.hpp"
#include "bundle/AttributeTransfer.hpp"
#include "identity/BackupSecret.hpp"
#include "io/tests/Fixtures.hpp"
#include "msg/Channel.hpp"
#include "msg/Message.hpp"
#include "protocol/BackupRequest.hpp"
#include "protocol/JobRemoved.hpp"
#include "protocol/JobsState.hpp"
#include "protocol/LocalPath.hpp"
#include "protocol/RunRequested.hpp"
#include "storage/AnnouncingStore.hpp"
#include "storage/Identifier.hpp"
#include "storage/StorageFull.hpp"
#include "storage/StorageGate.hpp"
#include "storage/tests/Fixtures.hpp"
#include "types/Constants.hpp"
#include "types/Json.hpp"

using backup::ExpandedBackups;
using backup::JobsFile;
using backup::Schedule;
using bundle::AttributeTransfer;
using fixtures::hello;
using fixtures::is_logged_by;
using fixtures::MemorySource;
using fixtures::read_file;
using fixtures::ScratchDirectory;
using fixtures::write_file;
using identity::BackupSecret;
using msg::Channel;
using protocol::BackupRequest;
using protocol::JobRemoved;
using protocol::JobsState;
using protocol::LocalPath;
using protocol::RunRequested;
using std::async;
using std::call_once;
using std::find_if;
using std::function;
using std::future_status;
using std::invalid_argument;
using std::launch;
using std::make_shared;
using std::make_unique;
using std::nullopt;
using std::once_flag;
using std::optional;
using std::promise;
using std::runtime_error;
using std::shared_future;
using std::shared_ptr;
using std::size_t;
using std::string;
using std::unique_ptr;
using std::vector;
using std::chrono::hours;
using std::chrono::milliseconds;
using std::chrono::minutes;
using std::chrono::seconds;
using std::chrono::steady_clock;
using std::filesystem::exists;
using std::filesystem::path;
using std::filesystem::permissions;
using std::filesystem::perms;
using std::this_thread::sleep_for;
using storage::AnnouncingStore;
using storage::Identifier;
using storage::StorageFull;
using storage::StorageGate;
using testing::Test;
using types::Json;

// The tests take this, which the schedule posts from another file, so nothing
// here would make its message's virtual to_string(), which next<>() casts to.
template class msg::Message<JobsState>;

namespace {

constexpr size_t max_object_bytes = 1024;
constexpr size_t max_layers = 2;

// How long a test waits for the schedule to get somewhere. Only a failing
// test waits this long; it is generous for a sanitizer build on a slow
// machine.
constexpr milliseconds patience = seconds(10);

// How long a test watches for a report that should not come.
constexpr milliseconds quiet_time(20);

constexpr milliseconds poll_time(1);

// Of a job that is to be looked at again while a test watches.
constexpr milliseconds soon(5);

constexpr auto damaged = "not jobs";

// One that keeps the first object it is put waiting until it is let go.
class GatedSource final : public MemorySource {
public:
    void put(const Identifier& identifier, const Data& body) const override {
        call_once(m_once, [this] {
            m_reached.set_value();
            m_let_go.wait();
        });
        MemorySource::put(identifier, body);
    }

    // Whether an object came to be put in time.
    [[nodiscard]] bool is_reached() {
        return m_reached.get_future().wait_for(patience) == future_status::ready;
    }

    void let_go() {
        m_gate.set_value();
    }

private:
    mutable once_flag m_once;
    mutable promise<void> m_reached;
    promise<void> m_gate;
    shared_future<void> m_let_go = m_gate.get_future().share();
};

// Each test has folders to back up, and hears what the schedule reports.
class ScheduleTest : public Test {
protected:
    void SetUp() override {
        Channel::post(StorageFull{false});

        for (const auto* const name : {"first", "second", "third"}) {
            write_file(folder(name) / "index.html", hello);
        }
    }

    [[nodiscard]] path folder(const string& name) const {
        return m_directory.path() / "folders" / name;
    }

    [[nodiscard]] path data_dir() const {
        return m_directory.path() / "data";
    }

    [[nodiscard]] shared_ptr<BackupSecret> secret() const {
        return make_shared<BackupSecret>(data_dir());
    }

    [[nodiscard]] static Schedule::Settings settings() {
        return {
            {
                max_object_bytes,
                max_layers,
                types::max_decompressed_content_size,
                AttributeTransfer({"*"}),
                {},
            },
        };
    }

    [[nodiscard]] shared_ptr<AnnouncingStore>
    announcing(const shared_ptr<MemorySource>& store = make_shared<MemorySource>()) {
        return make_shared<AnnouncingStore>(
            store, Identifier::parse(string("sha256/") + fixtures::hello_hash), m_storage_gate);
    }

    void start(const shared_ptr<MemorySource>& store = make_shared<MemorySource>(),
               const Schedule::Settings& given = settings()) {
        m_store = announcing(store);
        m_schedule = make_unique<Schedule>(m_store, data_dir(), secret(), given);
    }

    // Starts on a store that keeps the backup of "first" under way.
    [[nodiscard]] shared_ptr<GatedSource> start_first() {
        auto store = make_shared<GatedSource>();

        start(store);
        configure("first");
        EXPECT_TRUE(store->is_reached());
        EXPECT_EQ(next_reports(3), (vector<string>{"", "first waiting", "first running"}));
        return store;
    }

    void stop() {
        m_schedule.reset();
    }

    [[nodiscard]] bool is_stopping() const {
        try {
            (void)m_store->has(Identifier::parse(string("sha256/") + fixtures::hello_hash));
        } catch (const runtime_error&) {
            return true;
        }

        return false;
    }

    [[nodiscard]] BackupRequest
    request(const string& name, optional<milliseconds> interval_ms = nullopt) const {
        return BackupRequest(LocalPath::parse(folder(name).string()), interval_ms);
    }

    [[nodiscard]] string job_id(const string& name) const {
        return request(name).job_id();
    }

    void configure(const string& name, optional<milliseconds> interval_ms = nullopt) const {
        Channel::post(request(name, interval_ms));
    }

    void remove(const string& name) const {
        Channel::post(JobRemoved{job_id(name)});
    }

    void run(const string& name) const {
        Channel::post(RunRequested{job_id(name)});
    }

    // As an earlier run of the node left the jobs.
    void save_jobs(const vector<string>& names) const {
        JobsFile::Jobs jobs;

        for (const auto& name : names) {
            jobs.emplace(job_id(name), JobsFile::Job{request(name), nullopt});
        }

        JobsFile(data_dir()).save(jobs);
    }

    [[nodiscard]] JobsFile::Jobs saved_jobs() const {
        return JobsFile(data_dir()).load();
    }

    [[nodiscard]] path expanded_file(const string& name) const {
        return ExpandedBackups(data_dir(), secret()).file(job_id(name));
    }

    // An error, which the schedule gives only for a damaged file, when there
    // is none in time.
    [[nodiscard]] JobsState next_state() {
        return m_reports.next<JobsState>(patience).value_or(JobsState{{}, "no report"});
    }

    [[nodiscard]] bool is_quiet() {
        return !m_reports.next<JobsState>(quiet_time).has_value();
    }

    // The next count reports, each as the folders in it and how each stands.
    [[nodiscard]] vector<string> next_reports(size_t count) {
        vector<string> reports;

        while (reports.size() < count) {
            const auto state = next_state();

            if (state.error) {
                reports.push_back(*state.error);
                break;
            }

            string text;

            for (const auto& job : state.jobs) {
                text += (text.empty() ? "" : ", ")
                        + path(job.at("directory").string()).filename().string() + " "
                        + job.at("status").string();
            }

            reports.push_back(text);
        }

        return reports;
    }

    // The first job reported from now on that is_wanted, or null when there is
    // none in time.
    [[nodiscard]] Json next_job(const function<bool(const Json&)>& is_wanted) {
        const auto deadline = steady_clock::now() + patience;

        while (steady_clock::now() < deadline) {
            const auto state = next_state();

            const auto wanted = find_if(state.jobs.begin(), state.jobs.end(), is_wanted);

            if (state.jobs.end() != wanted) {
                return *wanted;
            }
        }

        return {};
    }

    // The one job there is, once it is looked at, or null when that fails.
    [[nodiscard]] Json looked_at() {
        bool is_begun = false;

        return next_job([&is_begun](const Json& job) {
            const auto is_running = "running" == job.at("status").string();

            is_begun = is_begun || is_running;
            return is_begun && !is_running;
        });
    }

private:
    ScratchDirectory m_directory;
    StorageGate m_storage_gate;
    Channel m_reports{JobsState::name};
    shared_ptr<AnnouncingStore> m_store;
    unique_ptr<Schedule> m_schedule;
};

} // namespace

TEST_F(ScheduleTest, ReportsThatThereAreNoneAsItStarts) {
    start();

    const auto state = next_state();

    EXPECT_TRUE(state.jobs.empty());
    EXPECT_FALSE(state.error.has_value());
    EXPECT_TRUE(is_quiet());
}

TEST_F(ScheduleTest, BacksUpAFolderAsItIsConfigured) {
    const auto store = make_shared<MemorySource>();

    start(store);
    configure("first", minutes(1));
    EXPECT_EQ(next_reports(2), (vector<string>{"", "first waiting"}));

    const auto running = next_state().jobs.at(0);

    EXPECT_EQ(running.at("status").string(), "running");
    EXPECT_TRUE(running.at("bundle").is_null());
    EXPECT_TRUE(running.at("backed_up_at").is_null());

    const auto done = next_state().jobs.at(0);

    EXPECT_EQ(done.at("job_id").string(), job_id("first"));
    EXPECT_EQ(done.at("directory").string(), folder("first").string());
    EXPECT_EQ(done.at("interval_seconds").real(), 60.0);
    EXPECT_EQ(done.at("status").string(), "waiting");
    EXPECT_TRUE(done.at("error").is_null());
    EXPECT_GT(done.at("checked_at").real(), 0.0);
    EXPECT_EQ(done.at("backed_up_at"), done.at("checked_at"));
    EXPECT_EQ(done.at("skipped").integer(), 0);
    EXPECT_TRUE(store->has(Identifier::parse(done.at("bundle").string())));
    EXPECT_TRUE(is_quiet());
}

TEST_F(ScheduleTest, SavesTheJobAndItsBundleExpanded) {
    start();
    configure("first", minutes(1));

    const auto bundle = Identifier::parse(looked_at().at("bundle").string());
    const auto job = saved_jobs().at(job_id("first"));

    EXPECT_EQ(job.request.to_string(), request("first", minutes(1)).to_string());
    ASSERT_TRUE(job.latest.has_value());
    // NOLINTNEXTLINE(bugprone-unchecked-optional-access)
    EXPECT_EQ(job.latest->bundle, bundle);
    EXPECT_TRUE(ExpandedBackups(data_dir(), secret()).load(job_id("first"), bundle).has_value());
}

TEST_F(ScheduleTest, LooksAtEachSavedJobAsItStarts) {
    save_jobs({"first", "second"});
    start();

    EXPECT_EQ(next_reports(1), (vector<string>{"first waiting, second waiting"}));
    (void)next_reports(3);
    EXPECT_EQ(next_reports(1), (vector<string>{"first waiting, second waiting"}));
    EXPECT_TRUE(is_quiet());

    for (const auto& [job_id, job] : saved_jobs()) {
        EXPECT_TRUE(job.latest.has_value());
    }
}

TEST_F(ScheduleTest, LooksAgainAtEachInterval) {
    start();
    configure("first", soon);

    const auto bundle = looked_at().at("bundle");

    write_file(folder("first") / "index.html", "changed");

    const auto changed =
        next_job([&bundle](const Json& job) { return job.at("bundle") != bundle; });

    EXPECT_FALSE(changed.is_null());
}

TEST_F(ScheduleTest, AJobWithNoIntervalIsGivenTheSetting) {
    auto given = settings();

    given.interval_ms = soon;
    start(make_shared<MemorySource>(), given);
    configure("first");
    EXPECT_EQ(looked_at().at("interval_seconds").real(), 0.005);

    EXPECT_FALSE(looked_at().is_null());
}

TEST_F(ScheduleTest, ConfiguredAgainKeepsItsBackupAndIsLookedAtAgain) {
    start();
    configure("first");

    const auto before = looked_at();

    configure("first", minutes(1));

    const auto after = looked_at();

    EXPECT_EQ(before.at("interval_seconds").real(), 3600.0);
    EXPECT_EQ(after.at("interval_seconds").real(), 60.0);
    EXPECT_EQ(after.at("bundle"), before.at("bundle"));
    EXPECT_EQ(after.at("backed_up_at"), before.at("backed_up_at"));
    EXPECT_GT(after.at("checked_at").real(), before.at("checked_at").real());
    EXPECT_EQ(saved_jobs().size(), 1U);
}

// The folder may have changed since the backup under way looked at it.
TEST_F(ScheduleTest, ConfiguredAgainWhileRunningIsLookedAtAgainAfter) {
    const auto store = start_first();

    configure("first", minutes(1));
    EXPECT_EQ(next_reports(1), (vector<string>{"first running"}));
    store->let_go();

    EXPECT_EQ(next_reports(3),
              (vector<string>{"first waiting", "first running", "first waiting"}));
    EXPECT_TRUE(is_quiet());
    EXPECT_EQ(saved_jobs().at(job_id("first")).request.interval_ms(), minutes(1));
}

TEST_F(ScheduleTest, AskedForIsLookedAtBeforeWhatIsDue) {
    const auto store = start_first();

    configure("second");
    configure("third");
    run("third");
    // One more, so that the run is taken before the backup under way ends.
    configure("second");
    EXPECT_EQ(next_reports(3).back(), "first running, second waiting, third waiting");
    store->let_go();

    EXPECT_EQ(next_reports(5), (vector<string>{
                                   "first waiting, second waiting, third waiting",
                                   "first waiting, second waiting, third running",
                                   "first waiting, second waiting, third waiting",
                                   "first waiting, second running, third waiting",
                                   "first waiting, second waiting, third waiting",
                               }));
}

TEST_F(ScheduleTest, AskedForWhileRunningIsLookedAtAgainAfter) {
    const auto store = start_first();

    run("first");
    // So that the run is taken before the backup under way ends.
    configure("second");
    (void)next_reports(1);
    store->let_go();

    EXPECT_EQ(next_reports(3), (vector<string>{
                                   "first waiting, second waiting",
                                   "first running, second waiting",
                                   "first waiting, second waiting",
                               }));
}

TEST_F(ScheduleTest, AChangeToMetadataAloneIsPublishedOnlyWhenAskedFor) {
    start();
    configure("first");

    const auto before = looked_at().at("bundle");

    permissions(folder("first") / "index.html", perms::owner_read);
    configure("first");
    EXPECT_EQ(looked_at().at("bundle"), before);
    run("first");
    EXPECT_NE(looked_at().at("bundle"), before);
}

TEST_F(ScheduleTest, RemovedIsForgottenButWhatItStoredIsKept) {
    const auto store = make_shared<MemorySource>();

    start(store);
    configure("first");

    const auto bundle = Identifier::parse(looked_at().at("bundle").string());

    EXPECT_TRUE(exists(expanded_file("first")));
    remove("first");
    EXPECT_EQ(next_reports(1), (vector<string>{""}));
    stop();

    EXPECT_TRUE(saved_jobs().empty());
    EXPECT_FALSE(exists(expanded_file("first")));
    EXPECT_TRUE(store->has(bundle));
}

TEST_F(ScheduleTest, RemovedWhileRunningStaysForgotten) {
    const auto store = start_first();

    remove("first");
    EXPECT_EQ(next_reports(1), (vector<string>{""}));
    store->let_go();
    configure("second");
    EXPECT_EQ(next_reports(3),
              (vector<string>{"second waiting", "second running", "second waiting"}));

    EXPECT_EQ(saved_jobs().count(job_id("first")), 0U);
    EXPECT_FALSE(exists(expanded_file("first")));
}

// What the backup under way finds is of the job that was removed.
TEST_F(ScheduleTest, RemovedAndConfiguredWhileRunningStartsOver) {
    const auto store = start_first();

    remove("first");
    configure("first");
    EXPECT_EQ(next_reports(2), (vector<string>{"", "first waiting"}));
    store->let_go();

    const auto running = next_state().jobs.at(0);

    EXPECT_EQ(running.at("status").string(), "running");
    EXPECT_TRUE(running.at("bundle").is_null());
    EXPECT_FALSE(next_state().jobs.at(0).at("bundle").is_null());
    EXPECT_TRUE(exists(expanded_file("first")));
}

TEST_F(ScheduleTest, GoesOnAfterAFolderThatCannotBeBackedUp) {
    start();
    configure("missing");

    const auto failed = looked_at();

    EXPECT_EQ(failed.at("status").string(), "failed");
    EXPECT_FALSE(failed.at("error").string().empty());
    EXPECT_TRUE(failed.at("bundle").is_null());
    EXPECT_EQ(failed.at("skipped").integer(), 0);

    write_file(folder("missing") / "index.html", hello);
    run("missing");

    const auto done = looked_at();

    EXPECT_EQ(done.at("status").string(), "waiting");
    EXPECT_TRUE(done.at("error").is_null());
    EXPECT_FALSE(done.at("bundle").is_null());
}

TEST_F(ScheduleTest, ABackupThatCannotBeSavedFails) {
    const auto store = start_first();

    write_file(JobsFile(data_dir()).file(), damaged);
    store->let_go();

    const auto failed = next_state().jobs.at(0);

    EXPECT_EQ(failed.at("status").string(), "failed");
    EXPECT_TRUE(failed.at("bundle").is_null());
    EXPECT_EQ(read_file(JobsFile(data_dir()).file()), damaged);
}

TEST_F(ScheduleTest, JobsThatCannotBeReadAreReportedAndRefuseEveryRequest) {
    const auto file = JobsFile(data_dir()).file();

    write_file(file, damaged);

    const auto ask = [this] {
        start();

        const auto error = next_state().error.value_or("");

        EXPECT_NE(error.find(JobsFile(data_dir()).file().string()), string::npos);
        configure("first");
        run("first");
        remove("first");
        EXPECT_TRUE(is_quiet());
        stop();
    };

    EXPECT_TRUE(is_logged_by(ask, "Nothing is backed up until the node is restarted"));
    EXPECT_EQ(read_file(file), damaged);
}

TEST_F(ScheduleTest, StoppedEndsTheBackupUnderWayAndStartsNoMore) {
    const auto store = start_first();

    configure("second");
    (void)next_reports(1);

    const auto stopping = async(launch::async, [this] { stop(); });
    const auto deadline = steady_clock::now() + patience;

    while (!is_stopping() && steady_clock::now() < deadline) {
        sleep_for(poll_time);
    }

    EXPECT_TRUE(is_stopping());
    store->let_go();
    ASSERT_EQ(stopping.wait_for(patience), future_status::ready);

    EXPECT_EQ(next_reports(1), (vector<string>{"first failed, second waiting"}));
    EXPECT_TRUE(is_quiet());
    EXPECT_FALSE(saved_jobs().at(job_id("first")).latest.has_value());
}

TEST_F(ScheduleTest, LogsWhatABackupFinds) {
    // One look each time, whose every report is heard, so that none is left
    // for the next time.
    const auto look = [this] {
        start();
        (void)looked_at();
        stop();
    };
    const auto name = folder("first").string();

    save_jobs({"first"});
    EXPECT_TRUE(is_logged_by(look, "Backed up " + name + " as sha256/"));
    EXPECT_TRUE(is_logged_by(look, name + " is unchanged since its backup sha256/"));
    permissions(folder("first") / "index.html", perms::owner_read);

    const auto* const held_back = "but for the metadata of 1 entries";

    EXPECT_TRUE(is_logged_by(look, held_back));
    // Nothing is newly held back, so what was is counted.
    EXPECT_TRUE(is_logged_by(look, held_back));
}

TEST_F(ScheduleTest, LogsARunOfAJobThereIsNot) {
    const auto ask = [this] {
        start();
        run("first");
        configure("second");
        (void)looked_at();
        stop();
    };

    EXPECT_TRUE(is_logged_by(ask, "There is no backup job " + job_id("first") + " to run"));
}

TEST_F(ScheduleTest, LogsARemovalOfAJobThereIsNot) {
    const auto ask = [this] {
        start();
        remove("first");
        configure("second");
        (void)looked_at();
        stop();
    };

    EXPECT_TRUE(is_logged_by(ask, "There is no backup job " + job_id("first") + " to remove"));
}

TEST_F(ScheduleTest, NeedsAStoreASecretAndAnInterval) {
    auto none = settings();

    none.interval_ms = milliseconds::zero();

    EXPECT_THROW(const Schedule schedule(nullptr, data_dir(), secret(), settings()),
                 invalid_argument);
    EXPECT_THROW(const Schedule schedule(announcing(), data_dir(), nullptr, settings()),
                 invalid_argument);
    EXPECT_THROW(const Schedule schedule(announcing(), data_dir(), secret(), none),
                 invalid_argument);
}
