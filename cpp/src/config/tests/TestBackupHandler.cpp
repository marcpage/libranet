#include <gtest/gtest.h>
#include <chrono>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

#include "config/BackupHandler.hpp"
#include "config/BackupReports.hpp"
#include "http/Problem.hpp"
#include "http/Request.hpp"
#include "http/Response.hpp"
#include "msg/Channel.hpp"
#include "msg/Message.hpp"
#include "net/Address.hpp"
#include "protocol/BackupRequest.hpp"
#include "protocol/BuildRequest.hpp"
#include "protocol/ExportRequest.hpp"
#include "protocol/JobsState.hpp"
#include "protocol/OnConflict.hpp"
#include "protocol/RestoreRequest.hpp"
#include "protocol/TasksState.hpp"
#include "types/Json.hpp"
#include "web/ConnectionInfo.hpp"

using config::BackupHandler;
using config::BackupReports;
using http::Problem;
using http::Request;
using http::Response;
using msg::Channel;
using net::Address;
using protocol::BackupRequest;
using protocol::BuildRequest;
using protocol::ExportRequest;
using protocol::JobsState;
using protocol::OnConflict;
using protocol::RestoreRequest;
using protocol::TasksState;
using std::optional;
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
template class msg::Message<BackupRequest>;
template class msg::Message<BuildRequest>;
template class msg::Message<ExportRequest>;
template class msg::Message<RestoreRequest>;

namespace {

// Far longer than a message takes to be heard.
constexpr milliseconds patience_ms = 5s;
constexpr milliseconds poll_ms = 1ms;

// Not whole seconds, as Retry-After must be.
constexpr milliseconds retry_after_ms = 6500ms;

constexpr string_view builds = "/config/api/builds";
constexpr string_view exports = "/config/api/exports";
constexpr string_view restores = "/config/api/restores";
constexpr string_view jobs = "/config/api/backups";
constexpr string_view json = "application/json";
constexpr string_view invalid_request = "https://libranet.org/problems/invalid-request";
constexpr string_view about_blank = "about:blank";

// One build, as backup::Tasks reports it.
constexpr string_view one_build = R"([{"build_id": "0123456789abcdef", "status": "waiting"}])";

// One export, as backup::Tasks reports it.
constexpr string_view one_export = R"([{"export_id": "fedcba9876543210", "status": "done"}])";

// One restore, as backup::Tasks reports it.
constexpr string_view one_restore = R"([{"restore_id": "0011223344556677", "status": "done"}])";

// One job, as backup::Schedule reports it.
constexpr string_view one_job = R"([{"job_id": "0123456789abcdef", "status": "waiting"}])";

// Of a folder that is not there.
constexpr string_view a_request = R"({"directory": "/nosuch/site"})";

// The problem response carries, once it is known to be one.
Json problem_of(const Response& response) {
    EXPECT_EQ(response.headers().get("Content-Type", ""), Problem::content_type);
    return Json::parse(response.body());
}

// What handler answers a request from a client on this machine with.
Response answer_of(const BackupHandler& handler, string_view method, string_view target,
                   string body = "", string_view content_type = "") {
    constexpr Address::Port client_port = 50'000;
    constexpr Address::Port config_port = 8'180;
    const ConnectionInfo connection(Address("127.0.0.1", client_port),
                                    Address("127.0.0.1", config_port));
    Response response;

    handler(Request::make(method, string(target), std::move(body), content_type), response,
            connection);
    return response;
}

// Posts state, and waits until reports has one of its kind, as last_report
// gives it.
template<typename State, typename LastReport>
void report_to(const BackupReports& reports, const State& state, LastReport last_report) {
    const auto deadline = steady_clock::now() + patience_ms;

    Channel::post(state);

    while (!(reports.*last_report)() && steady_clock::now() < deadline) {
        sleep_for(poll_ms);
    }

    ASSERT_TRUE((reports.*last_report)().has_value());
}

// Each test has the handler of builds, and hears what is asked for.
class BackupHandlerTest : public Test {
protected:
    [[nodiscard]] Response answer(string_view method, string_view target, string body = "",
                                  string_view content_type = "") const {
        return answer_of(m_handler, method, target, std::move(body), content_type);
    }

    [[nodiscard]] Response post(string_view body) const {
        return answer("POST", builds, string(body), json);
    }

    void report(const TasksState& state) const {
        report_to(m_reports, state, &BackupReports::tasks);
    }

    [[nodiscard]] bool is_nothing_asked_for() const {
        return m_asked.empty();
    }

    [[nodiscard]] optional<BuildRequest> asked_for() {
        return m_asked.next<BuildRequest>(patience_ms);
    }

private:
    BackupReports m_reports;
    Channel m_asked{BuildRequest::name};
    BackupHandler m_handler = BackupHandler::for_builds(m_reports, retry_after_ms);
};

// Each test has the handler of exports, and hears what is asked for.
class BackupHandlerOfExportsTest : public Test {
protected:
    [[nodiscard]] Response get() const {
        return answer_of(m_handler, "GET", exports);
    }

    [[nodiscard]] Response post(string_view body) const {
        return answer_of(m_handler, "POST", exports, string(body), json);
    }

    void report(const TasksState& state) const {
        report_to(m_reports, state, &BackupReports::tasks);
    }

    [[nodiscard]] bool is_nothing_asked_for() const {
        return m_asked.empty();
    }

    [[nodiscard]] optional<ExportRequest> asked_for() {
        return m_asked.next<ExportRequest>(patience_ms);
    }

private:
    BackupReports m_reports;
    Channel m_asked{ExportRequest::name};
    BackupHandler m_handler = BackupHandler::for_exports(m_reports, retry_after_ms);
};

// Each test has the handler of restores, and hears what is asked for.
class BackupHandlerOfRestoresTest : public Test {
protected:
    [[nodiscard]] Response get() const {
        return answer_of(m_handler, "GET", restores);
    }

    [[nodiscard]] Response post(string_view body) const {
        return answer_of(m_handler, "POST", restores, string(body), json);
    }

    void report(const TasksState& state) const {
        report_to(m_reports, state, &BackupReports::tasks);
    }

    [[nodiscard]] bool is_nothing_asked_for() const {
        return m_asked.empty();
    }

    [[nodiscard]] optional<RestoreRequest> asked_for() {
        return m_asked.next<RestoreRequest>(patience_ms);
    }

private:
    BackupReports m_reports;
    Channel m_asked{RestoreRequest::name};
    BackupHandler m_handler = BackupHandler::for_restores(m_reports, retry_after_ms);
};

// Each test has the handler of backup jobs, and hears what is asked for.
class BackupHandlerOfJobsTest : public Test {
protected:
    [[nodiscard]] Response get() const {
        return answer_of(m_handler, "GET", jobs);
    }

    [[nodiscard]] Response post(string_view body) const {
        return answer_of(m_handler, "POST", jobs, string(body), json);
    }

    void report(const JobsState& state) const {
        report_to(m_reports, state, &BackupReports::jobs);
    }

    [[nodiscard]] bool is_nothing_asked_for() const {
        return m_asked.empty();
    }

    [[nodiscard]] optional<BackupRequest> asked_for() {
        return m_asked.next<BackupRequest>(patience_ms);
    }

private:
    BackupReports m_reports;
    Channel m_asked{BackupRequest::name};
    BackupHandler m_handler = BackupHandler::for_jobs(m_reports, retry_after_ms);
};

} // namespace

// The tests read optionals after ASSERT_TRUE(x.has_value()), which this
// check does not follow.
// NOLINTBEGIN(bugprone-unchecked-optional-access)

TEST_F(BackupHandlerTest, ListsEachReported) {
    report(TasksState{Json::parse(one_build).array(), {}, {}});

    const auto response = answer("GET", builds);

    ASSERT_EQ(response.status_code(), 200) << response.body();
    EXPECT_EQ(response.headers().get("Content-Type", ""), json);
    EXPECT_EQ(Json::parse(response.body()),
              Json::parse(R"({"builds": )" + string(one_build) + "}"));
}

TEST_F(BackupHandlerTest, ListsNoneWhenNoneIsReported) {
    report(TasksState{});

    const auto response = answer("GET", builds);

    ASSERT_EQ(response.status_code(), 200) << response.body();
    EXPECT_EQ(response.body(), R"({"builds":[]})");
}

// An empty list would say that there are none.
TEST_F(BackupHandlerTest, HasTheClientAskAgainBeforeTheFirstReport) {
    const auto response = answer("GET", builds);

    ASSERT_EQ(response.status_code(), 503) << response.body();
    EXPECT_EQ(response.headers().get("Retry-After", ""), "7");
    EXPECT_EQ(problem_of(response).at("type").string(), about_blank);
}

TEST_F(BackupHandlerTest, PostsWhatIsAskedForAndGivesItsId) {
    const auto response = post(R"({"directory": "/nosuch/site", "password": "secret"})");

    ASSERT_EQ(response.status_code(), 202) << response.body();
    EXPECT_EQ(response.headers().get("Content-Type", ""), json);

    const auto asked = asked_for();

    ASSERT_TRUE(asked.has_value());
    EXPECT_EQ(asked->directory().to_string(), "/nosuch/site");
    EXPECT_EQ(asked->password(), "secret");
    EXPECT_EQ(Json::parse(response.body()),
              Json(Json::Object{{"build_id", Json(asked->build_id())}}));
}

TEST_F(BackupHandlerTest, RefusesARequestThatCannotBeUsedSayingWhy) {
    struct Refused {
        string_view body;
        string_view why;
    };

    for (const auto& refused : {
             Refused{"not JSON", ""},
             Refused{"{}", "\"directory\""},
             Refused{R"({"directory": "site"})", "absolute"},
             Refused{R"({"directory": "/"})", "root"},
             Refused{R"({"directory": "/site", "password": ""})", "password"},
         }) {
        const auto response = post(refused.body);

        ASSERT_EQ(response.status_code(), 400) << refused.body << response.body();

        const auto problem = problem_of(response);

        EXPECT_EQ(problem.at("type").string(), invalid_request) << refused.body;
        EXPECT_NE(problem.at("detail").string().find(refused.why), string::npos)
            << response.body();
    }

    EXPECT_TRUE(is_nothing_asked_for());
}

// A page of another site can send a form without asking the node first.
TEST_F(BackupHandlerTest, RefusesABodyThatDoesNotSayItIsJson) {
    const auto response = answer("POST", builds, string(a_request), "text/plain");

    EXPECT_EQ(response.status_code(), 415) << response.body();
    EXPECT_TRUE(is_nothing_asked_for());
}

TEST_F(BackupHandlerTest, GivesAnErrorReportedInPlaceOfEitherAnswer) {
    report(TasksState{{}, {}, {}, "tasks.json is not JSON"});

    for (const auto& response : {answer("GET", builds), post(a_request)}) {
        ASSERT_EQ(response.status_code(), 500) << response.body();
        EXPECT_EQ(problem_of(response).at("detail").string(), "tasks.json is not JSON");
    }

    EXPECT_TRUE(is_nothing_asked_for());
}

TEST_F(BackupHandlerTest, RefusesAnyOtherMethod) {
    for (const auto* const method : {"HEAD", "PUT", "PATCH", "DELETE"}) {
        const auto response = answer(method, builds);

        EXPECT_EQ(response.status_code(), 405) << method;
        EXPECT_EQ(response.headers().get("Allow", ""), "GET, POST") << method;
    }
}

TEST_F(BackupHandlerTest, HasNothingBeneathItsPath) {
    for (const auto* const target : {"/config/api/builds/", "/config/api/builds/x"}) {
        EXPECT_EQ(answer("GET", target).status_code(), 404) << target;
        EXPECT_EQ(answer("POST", target, string(a_request), json).status_code(), 404) << target;
    }

    EXPECT_TRUE(is_nothing_asked_for());
}

// And none of the builds reported with them.
TEST_F(BackupHandlerOfExportsTest, ListsEachReported) {
    report(TasksState{Json::parse(one_build).array(), Json::parse(one_export).array(), {}});

    const auto response = get();

    ASSERT_EQ(response.status_code(), 200) << response.body();
    EXPECT_EQ(Json::parse(response.body()),
              Json::parse(R"({"exports": )" + string(one_export) + "}"));
}

TEST_F(BackupHandlerOfExportsTest, HasTheClientAskAgainBeforeTheFirstReport) {
    const auto response = get();

    ASSERT_EQ(response.status_code(), 503) << response.body();
    EXPECT_EQ(response.headers().get("Retry-After", ""), "7");
}

TEST_F(BackupHandlerOfExportsTest, PostsTheExportAskedForAndGivesItsId) {
    const auto bundle = "sha256/" + string(64, 'a');
    const auto response = post(R"({"bundle": ")" + bundle
                               + R"(", "archive": "/nosuch/site.zip", "on_conflict": "overwrite",)"
                               + R"( "password": "secret"})");

    ASSERT_EQ(response.status_code(), 202) << response.body();

    const auto asked = asked_for();

    ASSERT_TRUE(asked.has_value());
    EXPECT_EQ(asked->bundle().to_string(), bundle);
    EXPECT_EQ(asked->archive().to_string(), "/nosuch/site.zip");
    EXPECT_EQ(asked->on_conflict(), OnConflict::Behavior::Overwrite);
    EXPECT_EQ(asked->password(), "secret");
    EXPECT_EQ(Json::parse(response.body()),
              Json(Json::Object{{"export_id", Json(asked->export_id())}}));
}

TEST_F(BackupHandlerOfExportsTest, RefusesAnExportThatCannotBeUsed) {
    const auto response = post(R"({"archive": "/nosuch/site.zip"})");

    ASSERT_EQ(response.status_code(), 400) << response.body();
    EXPECT_EQ(problem_of(response).at("type").string(), invalid_request);
    EXPECT_TRUE(is_nothing_asked_for());
}

TEST_F(BackupHandlerOfExportsTest, GivesAnErrorReportedInPlaceOfEitherAnswer) {
    report(TasksState{{}, {}, {}, "tasks.json is not JSON"});

    for (const auto& response : {get(), post(R"({"archive": "/nosuch/site.zip"})")}) {
        ASSERT_EQ(response.status_code(), 500) << response.body();
        EXPECT_EQ(problem_of(response).at("detail").string(), "tasks.json is not JSON");
    }

    EXPECT_TRUE(is_nothing_asked_for());
}

// And none of the builds reported with them.
TEST_F(BackupHandlerOfRestoresTest, ListsEachReported) {
    report(TasksState{Json::parse(one_build).array(), {}, Json::parse(one_restore).array()});

    const auto response = get();

    ASSERT_EQ(response.status_code(), 200) << response.body();
    EXPECT_EQ(Json::parse(response.body()),
              Json::parse(R"({"restores": )" + string(one_restore) + "}"));
}

TEST_F(BackupHandlerOfRestoresTest, HasTheClientAskAgainBeforeTheFirstReport) {
    const auto response = get();

    ASSERT_EQ(response.status_code(), 503) << response.body();
    EXPECT_EQ(response.headers().get("Retry-After", ""), "7");
}

TEST_F(BackupHandlerOfRestoresTest, PostsTheRestoreAskedForAndGivesItsId) {
    const auto bundle = "sha256/" + string(64, 'a');
    const auto response = post(R"({"bundle": ")" + bundle
                               + R"(", "directory": "/nosuch/site", "on_conflict": "overwrite"})");

    ASSERT_EQ(response.status_code(), 202) << response.body();

    const auto asked = asked_for();

    ASSERT_TRUE(asked.has_value());
    EXPECT_EQ(asked->bundle().to_string(), bundle);
    EXPECT_EQ(asked->directory().to_string(), "/nosuch/site");
    EXPECT_EQ(asked->on_conflict(), OnConflict::Behavior::Overwrite);
    EXPECT_EQ(Json::parse(response.body()),
              Json(Json::Object{{"restore_id", Json(asked->restore_id())}}));
}

TEST_F(BackupHandlerOfRestoresTest, RefusesARestoreThatCannotBeUsed) {
    const auto response = post(a_request);

    ASSERT_EQ(response.status_code(), 400) << response.body();
    EXPECT_EQ(problem_of(response).at("type").string(), invalid_request);
    EXPECT_TRUE(is_nothing_asked_for());
}

TEST_F(BackupHandlerOfRestoresTest, GivesAnErrorReportedInPlaceOfEitherAnswer) {
    report(TasksState{{}, {}, {}, "tasks.json is not JSON"});

    for (const auto& response : {get(), post(a_request)}) {
        ASSERT_EQ(response.status_code(), 500) << response.body();
        EXPECT_EQ(problem_of(response).at("detail").string(), "tasks.json is not JSON");
    }

    EXPECT_TRUE(is_nothing_asked_for());
}

TEST_F(BackupHandlerOfJobsTest, ListsEachReported) {
    report(JobsState{Json::parse(one_job).array()});

    const auto response = get();

    ASSERT_EQ(response.status_code(), 200) << response.body();
    EXPECT_EQ(Json::parse(response.body()), Json::parse(R"({"jobs": )" + string(one_job) + "}"));
}

TEST_F(BackupHandlerOfJobsTest, HasTheClientAskAgainBeforeTheFirstReport) {
    const auto response = get();

    ASSERT_EQ(response.status_code(), 503) << response.body();
    EXPECT_EQ(response.headers().get("Retry-After", ""), "7");
}

TEST_F(BackupHandlerOfJobsTest, PostsTheJobAskedForAndGivesItsId) {
    const auto response = post(R"({"directory": "/nosuch/site", "interval_seconds": 900})");

    ASSERT_EQ(response.status_code(), 202) << response.body();

    const auto asked = asked_for();

    ASSERT_TRUE(asked.has_value());
    EXPECT_EQ(asked->directory().to_string(), "/nosuch/site");
    EXPECT_EQ(asked->interval_ms(), 900s);
    EXPECT_EQ(Json::parse(response.body()), Json(Json::Object{{"job_id", Json(asked->job_id())}}));
}

TEST_F(BackupHandlerOfJobsTest, RefusesAJobThatCannotBeUsed) {
    const auto response = post(R"({"directory": "/nosuch/site", "interval_seconds": 0})");

    ASSERT_EQ(response.status_code(), 400) << response.body();
    EXPECT_EQ(problem_of(response).at("type").string(), invalid_request);
    EXPECT_TRUE(is_nothing_asked_for());
}

TEST_F(BackupHandlerOfJobsTest, GivesAnErrorReportedInPlaceOfEitherAnswer) {
    report(JobsState{{}, "backup_jobs.json is not JSON"});

    for (const auto& response : {get(), post(a_request)}) {
        ASSERT_EQ(response.status_code(), 500) << response.body();
        EXPECT_EQ(problem_of(response).at("detail").string(), "backup_jobs.json is not JSON");
    }

    EXPECT_TRUE(is_nothing_asked_for());
}

// NOLINTEND(bugprone-unchecked-optional-access)
