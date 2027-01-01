#include <gtest/gtest.h>
#include <algorithm>
#include <chrono>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "config/BackupReports.hpp"
#include "logger/ILogOutput.hpp"
#include "logger/Logger.hpp"
#include "msg/Channel.hpp"
#include "protocol/JobsState.hpp"
#include "protocol/TasksState.hpp"
#include "types/Json.hpp"

using config::BackupReports;
using logger::ILogOutput;
using logger::Logger;
using msg::Channel;
using protocol::JobsState;
using protocol::TasksState;
using std::any_of;
using std::make_shared;
using std::make_unique;
using std::mutex;
using std::scoped_lock;
using std::shared_ptr;
using std::string;
using std::string_view;
using std::vector;
using std::chrono::milliseconds;
using std::chrono::steady_clock;
using std::this_thread::sleep_for;
using testing::Test;
using types::Json;
using namespace std::chrono_literals;

namespace {

// Far longer than a report takes to be heard.
constexpr milliseconds patience_ms = 5s;
constexpr milliseconds poll_ms = 1ms;

// Whether predicate comes to hold.
template<typename Predicate>
bool wait_until(Predicate predicate) {
    const auto deadline = steady_clock::now() + patience_ms;

    while (!predicate()) {
        if (steady_clock::now() >= deadline) {
            return false;
        }

        sleep_for(poll_ms);
    }

    return true;
}

// One build, as GET /config/api/builds serves it.
Json::Array one_build() {
    return Json::parse(R"([{"build_id": "0123456789abcdef", "status": "waiting"}])").array();
}

// One job, as GET /config/api/backups serves it.
Json::Array one_job() {
    return Json::parse(R"([{"job_id": "fedcba9876543210", "status": "idle"}])").array();
}

// Keeps each line it is given, where a test can read them while the Logger
// owns it.
class KeepingOutput : public ILogOutput {
public:
    using Lines = vector<string>;

    explicit KeepingOutput(shared_ptr<Lines> lines, shared_ptr<mutex> guard)
        : m_lines(std::move(lines))
        , m_guard(std::move(guard)) {}

    void log(string_view line) override {
        const scoped_lock lock(*m_guard);

        m_lines->emplace_back(line);
    }

private:
    shared_ptr<Lines> m_lines;
    shared_ptr<mutex> m_guard;
};

// Each test keeps what is logged.
class BackupReportsTest : public Test {
protected:
    void SetUp() override {
        Logger::remove_all_outputs();
        Logger::add_output(make_unique<KeepingOutput>(m_lines, m_guard));
        Logger::reset_levels(Logger::Level::Info);
    }

    void TearDown() override {
        Logger::remove_all_outputs();
    }

    // Whether a line logged holds text.
    [[nodiscard]] bool logged(string_view text) const {
        const scoped_lock lock(*m_guard);

        return any_of(m_lines->begin(), m_lines->end(), [text](const string& line) {
            return string::npos != line.find(text);
        });
    }

private:
    shared_ptr<KeepingOutput::Lines> m_lines = make_shared<KeepingOutput::Lines>();
    shared_ptr<mutex> m_guard = make_shared<mutex>();
};

} // namespace

// The tests read optionals after ASSERT_TRUE(x.has_value()), which this
// check does not follow.
// NOLINTBEGIN(bugprone-unchecked-optional-access)

// So that an endpoint can say it does not know yet, rather than that there
// are none.
TEST_F(BackupReportsTest, ThereIsNoneBeforeTheFirst) {
    const BackupReports reports;

    EXPECT_FALSE(reports.tasks().has_value());
    EXPECT_FALSE(reports.jobs().has_value());
}

TEST_F(BackupReportsTest, TasksAreKeptAsReported) {
    const BackupReports reports;

    Channel::post(TasksState{one_build(), {}, {}});

    ASSERT_TRUE(wait_until([&reports] { return reports.tasks().has_value(); }));

    const auto tasks = reports.tasks();

    EXPECT_EQ(tasks->builds, one_build());
    EXPECT_FALSE(tasks->error.has_value());
    EXPECT_FALSE(reports.jobs().has_value());
}

TEST_F(BackupReportsTest, JobsAreKeptAsReported) {
    const BackupReports reports;

    Channel::post(JobsState{one_job()});

    ASSERT_TRUE(wait_until([&reports] { return reports.jobs().has_value(); }));

    const auto jobs = reports.jobs();

    EXPECT_EQ(jobs->jobs, one_job());
    EXPECT_FALSE(jobs->error.has_value());
    EXPECT_FALSE(reports.tasks().has_value());
}

// Having none to list is a report, unlike having heard nothing.
TEST_F(BackupReportsTest, ReportOfNoneIsKept) {
    const BackupReports reports;

    Channel::post(TasksState{});
    Channel::post(JobsState{});

    ASSERT_TRUE(wait_until([&reports] { return reports.jobs().has_value(); }));
    ASSERT_TRUE(reports.tasks().has_value());
    EXPECT_TRUE(reports.tasks()->builds.empty());
    EXPECT_TRUE(reports.jobs()->jobs.empty());
}

TEST_F(BackupReportsTest, EachReportReplacesTheOneBefore) {
    const BackupReports reports;

    Channel::post(TasksState{one_build(), {}, {}});
    Channel::post(JobsState{one_job()});
    Channel::post(TasksState{});
    Channel::post(JobsState{{}, "backup_jobs.json is not JSON"});

    ASSERT_TRUE(wait_until([&reports] {
        const auto jobs = reports.jobs();

        return jobs && jobs->error;
    }));
    EXPECT_EQ(reports.jobs()->error, "backup_jobs.json is not JSON");
    EXPECT_TRUE(reports.jobs()->jobs.empty());
    ASSERT_TRUE(reports.tasks().has_value());
    EXPECT_TRUE(reports.tasks()->builds.empty());
}

TEST_F(BackupReportsTest, TasksMayBeAnError) {
    const BackupReports reports;

    Channel::post(TasksState{{}, {}, {}, "no builds here"});

    ASSERT_TRUE(wait_until([&reports] { return reports.tasks().has_value(); }));
    EXPECT_EQ(reports.tasks()->error, "no builds here");
}

// Reports are heard in the order posted, so the other message has been
// dropped once the report after it is heard.
TEST_F(BackupReportsTest, OtherMessageIsLoggedAndDropped) {
    const BackupReports reports;

    Channel::post(TasksState{one_build(), {}, {}});
    Channel::post(TasksState::name, string("not a report"));
    Channel::post(JobsState{});

    ASSERT_TRUE(wait_until([&reports] { return reports.jobs().has_value(); }));
    ASSERT_TRUE(reports.tasks().has_value());
    EXPECT_EQ(reports.tasks()->builds, one_build());
    EXPECT_TRUE(logged("not a report"));
}

// NOLINTEND(bugprone-unchecked-optional-access)
