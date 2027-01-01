#include <gtest/gtest.h>
#include <chrono>
#include <string>
#include <string_view>
#include <thread>

#include "config/BackupJobHandler.hpp"
#include "config/BackupReports.hpp"
#include "http/Problem.hpp"
#include "http/Request.hpp"
#include "http/Response.hpp"
#include "msg/Channel.hpp"
#include "msg/Message.hpp"
#include "net/Address.hpp"
#include "protocol/JobRemoved.hpp"
#include "protocol/JobsState.hpp"
#include "protocol/RunRequested.hpp"
#include "types/Json.hpp"
#include "web/ConnectionInfo.hpp"

using config::BackupJobHandler;
using config::BackupReports;
using http::Problem;
using http::Request;
using http::Response;
using msg::Channel;
using net::Address;
using protocol::JobRemoved;
using protocol::JobsState;
using protocol::RunRequested;
using std::string;
using std::string_view;
using std::chrono::milliseconds;
using std::chrono::steady_clock;
using std::this_thread::sleep_for;
using testing::Test;
using types::Json;
using web::ConnectionInfo;
using namespace std::chrono_literals;

// The tests take these, which the handler posts from another file, so nothing
// here would make their messages' virtual to_string(), which next<>() casts
// to.
template class msg::Message<JobRemoved>;
template class msg::Message<RunRequested>;

namespace {

// Far longer than a message takes to be heard.
constexpr milliseconds patience_ms = 5s;
constexpr milliseconds poll_ms = 1ms;

constexpr string_view job = "/config/api/backups/0123456789abcdef";
constexpr string_view run = "/config/api/backups/0123456789abcdef/run";
constexpr string_view answered_id = R"({"job_id":"0123456789abcdef"})";

// Each test has the handler, and hears what is asked for.
class BackupJobHandlerTest : public Test {
protected:
    // What a request from a client on this machine is answered with.
    [[nodiscard]] Response answer(string_view method, string_view target) const {
        constexpr Address::Port client_port = 50'000;
        constexpr Address::Port config_port = 8'180;
        const ConnectionInfo connection(Address("127.0.0.1", client_port),
                                        Address("127.0.0.1", config_port));
        Response response;

        m_handler(Request::make(method, string(target), "", ""), response, connection);
        return response;
    }

    // Posts state, and waits until it is the last report.
    void report(const JobsState& state) const {
        const auto deadline = steady_clock::now() + patience_ms;

        Channel::post(state);

        while (!m_reports.jobs() && steady_clock::now() < deadline) {
            sleep_for(poll_ms);
        }

        ASSERT_TRUE(m_reports.jobs().has_value());
    }

    [[nodiscard]] bool is_nothing_asked_for() const {
        return m_removals.empty() && m_runs.empty();
    }

    // The job next asked to be removed, or to be run, or "" when none is.
    [[nodiscard]] string removed() {
        return m_removals.next<JobRemoved>(patience_ms).value_or(JobRemoved{}).job_id;
    }

    [[nodiscard]] string run_asked_for() {
        return m_runs.next<RunRequested>(patience_ms).value_or(RunRequested{}).job_id;
    }

private:
    BackupReports m_reports;
    Channel m_removals{JobRemoved::name};
    Channel m_runs{RunRequested::name};
    BackupJobHandler m_handler{m_reports};
};

} // namespace

TEST_F(BackupJobHandlerTest, PostsARemovalAndGivesTheJobsId) {
    const auto response = answer("DELETE", job);

    ASSERT_EQ(response.status_code(), 202) << response.body();
    EXPECT_EQ(response.headers().get("Content-Type", ""), "application/json");
    EXPECT_EQ(response.body(), answered_id);
    EXPECT_EQ(removed(), "0123456789abcdef");
    EXPECT_TRUE(is_nothing_asked_for());
}

TEST_F(BackupJobHandlerTest, PostsARunAndGivesTheJobsId) {
    const auto response = answer("POST", run);

    ASSERT_EQ(response.status_code(), 202) << response.body();
    EXPECT_EQ(response.headers().get("Content-Type", ""), "application/json");
    EXPECT_EQ(response.body(), answered_id);
    EXPECT_EQ(run_asked_for(), "0123456789abcdef");
    EXPECT_TRUE(is_nothing_asked_for());
}

TEST_F(BackupJobHandlerTest, TakesAnIdInEitherCase) {
    EXPECT_EQ(answer("DELETE", "/config/api/backups/0123456789ABCDEF").body(), answered_id);
    EXPECT_EQ(answer("POST", "/config/api/backups/0123456789AbcDEF/run").body(), answered_id);
    EXPECT_EQ(removed(), "0123456789abcdef");
    EXPECT_EQ(run_asked_for(), "0123456789abcdef");
}

// Of a jobs file that can be read, whether or not it has the job.
TEST_F(BackupJobHandlerTest, AcceptsAJobThatIsNotReported) {
    report(JobsState{});

    EXPECT_EQ(answer("DELETE", job).status_code(), 202);
    EXPECT_EQ(answer("POST", run).status_code(), 202);
}

TEST_F(BackupJobHandlerTest, GivesAnErrorReportedInPlaceOfEitherAnswer) {
    report(JobsState{{}, "backup_jobs.json is not JSON"});

    for (const auto& response : {answer("DELETE", job), answer("POST", run)}) {
        ASSERT_EQ(response.status_code(), 500) << response.body();
        EXPECT_EQ(response.headers().get("Content-Type", ""), Problem::content_type);
        EXPECT_EQ(Json::parse(response.body()).at("detail").string(),
                  "backup_jobs.json is not JSON");
    }

    EXPECT_TRUE(is_nothing_asked_for());
}

TEST_F(BackupJobHandlerTest, TakesOnlyDeleteOfAJob) {
    for (const auto* const method : {"GET", "HEAD", "POST", "PUT", "PATCH"}) {
        const auto response = answer(method, job);

        EXPECT_EQ(response.status_code(), 405) << method;
        EXPECT_EQ(response.headers().get("Allow", ""), "DELETE") << method;
    }

    EXPECT_TRUE(is_nothing_asked_for());
}

TEST_F(BackupJobHandlerTest, TakesOnlyPostOfARun) {
    for (const auto* const method : {"GET", "HEAD", "PUT", "PATCH", "DELETE"}) {
        const auto response = answer(method, run);

        EXPECT_EQ(response.status_code(), 405) << method;
        EXPECT_EQ(response.headers().get("Allow", ""), "POST") << method;
    }

    EXPECT_TRUE(is_nothing_asked_for());
}

TEST_F(BackupJobHandlerTest, HasNothingAtAnyOtherPath) {
    for (const auto* const target : {
             "/config/api/backups",
             "/config/api/backups/",
             "/config/api/backups//run",
             "/config/api/backups/run",
             "/config/api/backups/0123456789abcde",
             "/config/api/backups/0123456789abcdefg",
             "/config/api/backups/0123456789abcdeg",
             "/config/api/backups/0123456789abcdef/",
             "/config/api/backups/0123456789abcdef/run/",
             "/config/api/backups/0123456789abcdef/runs",
             "/config/api/backups/0123456789abcdef/x/run",
         }) {
        EXPECT_EQ(answer("DELETE", target).status_code(), 404) << target;
        EXPECT_EQ(answer("POST", target).status_code(), 404) << target;
    }

    EXPECT_TRUE(is_nothing_asked_for());
}
