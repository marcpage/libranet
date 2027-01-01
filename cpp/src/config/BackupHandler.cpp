#include "BackupHandler.hpp"

#include <chrono>
#include <initializer_list>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "BackupReports.hpp"
#include "http/HeaderNames.hpp"
#include "http/MediaTypes.hpp"
#include "http/Methods.hpp"
#include "http/Problem.hpp"
#include "http/Request.hpp"
#include "http/Response.hpp"
#include "http/ResponseCode.hpp"
#include "logger/Logger.hpp"
#include "msg/Channel.hpp"
#include "protocol/BackupRequest.hpp"
#include "protocol/BuildRequest.hpp"
#include "protocol/ExportRequest.hpp"
#include "protocol/JobsState.hpp"
#include "protocol/RestoreRequest.hpp"
#include "protocol/TasksState.hpp"
#include "types/Json.hpp"
#include "web/ConnectionInfo.hpp"
#include "web/Refusals.hpp"

using config::BackupHandler;
using config::BackupReports;
using http::get_method;
using http::json_content_type;
using http::post_method;
using http::Problem;
using http::Request;
using http::Response;
using http::ResponseCode;
using http::retry_after_header;
using msg::Channel;
using protocol::BackupRequest;
using protocol::BuildRequest;
using protocol::ExportRequest;
using protocol::JobsState;
using protocol::RestoreRequest;
using protocol::TasksState;
using std::initializer_list;
using std::invalid_argument;
using std::nullopt;
using std::optional;
using std::string;
using std::string_view;
using std::to_string;
using std::chrono::seconds;
using types::Json;
using web::ConnectionInfo;
using web::Refusals;

namespace {

using Status = ResponseCode::Status;

// Those each path takes, as Allow names them.
constexpr initializer_list<string_view> methods{get_method, post_method};

// What state, the last there was of the node's backup work, reports as entries,
// or none when there was none.
template<typename Report, typename State>
optional<Report> entries_of(optional<State> state, Json::Array State::* entries) {
    if (!state) {
        return nullopt;
    }

    return Report{std::move((*state).*entries), std::move(state->error)};
}

// Posts the Asked that body holds, and gives its id.
template<typename Asked>
string post_parsed(string_view body, string (Asked::*id_of)() const) {
    const auto asked = Asked::parse(body);

    lInfo << "Asked for" << string(asked);
    Channel::post(asked);
    return (asked.*id_of)();
}

} // namespace

namespace config {

BackupHandler BackupHandler::for_builds(const BackupReports& reports,
                                        Milliseconds retry_after_ms) {
    Work work;

    work.path = builds_path;
    work.list_key = "builds";
    work.id_key = "build_id";
    work.last_report = [&reports] {
        return entries_of<Report>(reports.tasks(), &TasksState::builds);
    };
    work.post = [](string_view body) {
        return post_parsed<BuildRequest>(body, &BuildRequest::build_id);
    };
    return {std::move(work), retry_after_ms};
}

BackupHandler BackupHandler::for_exports(const BackupReports& reports,
                                         Milliseconds retry_after_ms) {
    Work work;

    work.path = exports_path;
    work.list_key = "exports";
    work.id_key = "export_id";
    work.last_report = [&reports] {
        return entries_of<Report>(reports.tasks(), &TasksState::exports);
    };
    work.post = [](string_view body) {
        return post_parsed<ExportRequest>(body, &ExportRequest::export_id);
    };
    return {std::move(work), retry_after_ms};
}

BackupHandler BackupHandler::for_restores(const BackupReports& reports,
                                          Milliseconds retry_after_ms) {
    Work work;

    work.path = restores_path;
    work.list_key = "restores";
    work.id_key = "restore_id";
    work.last_report = [&reports] {
        return entries_of<Report>(reports.tasks(), &TasksState::restores);
    };
    work.post = [](string_view body) {
        return post_parsed<RestoreRequest>(body, &RestoreRequest::restore_id);
    };
    return {std::move(work), retry_after_ms};
}

BackupHandler BackupHandler::for_jobs(const BackupReports& reports, Milliseconds retry_after_ms) {
    Work work;

    work.path = jobs_path;
    work.list_key = "jobs";
    work.id_key = "job_id";
    work.last_report = [&reports] {
        return entries_of<Report>(reports.jobs(), &JobsState::jobs);
    };
    work.post = [](string_view body) {
        return post_parsed<BackupRequest>(body, &BackupRequest::job_id);
    };
    return {std::move(work), retry_after_ms};
}

BackupHandler::BackupHandler(Work work, Milliseconds retry_after_ms)
    : m_work(std::move(work))
    , m_retry_after_ms(retry_after_ms) {}

void BackupHandler::operator()(const Request& request, Response& response,
                               const ConnectionInfo& connection) const {
    if (m_work.path != request.path()) {
        Problem::answer_not_found(response);
        return;
    }

    const auto is_get = get_method == request.method();

    if (!is_get && post_method != request.method()) {
        Problem::answer_method_not_allowed(request, methods, response);
        return;
    }

    auto report = m_work.last_report();

    if (report && report->error) {
        Refusals::answer(Problem(Status::InternalServerError, *report->error), request, connection,
                         response);
    } else if (is_get) {
        _answer_list(std::move(report), response);
    } else if (Refusals::accept_json_or_answer(request, connection, response)) {
        _answer_post(request, response, connection);
    }
}

void BackupHandler::_answer_list(optional<Report> report, Response& response) const {
    if (!report) {
        Problem(Status::ServiceUnavailable, "The node has not reported its "
                                                + string(m_work.list_key) + " yet.")
            .answer(response);
        response.headers().set(retry_after_header,
                               to_string(std::chrono::ceil<seconds>(m_retry_after_ms).count()));
        return;
    }

    const Json listed(Json::Object{{string(m_work.list_key), Json(std::move(report->entries))}});

    response.answer(Status::Ok, json_content_type, listed.to_string());
}

void BackupHandler::_answer_post(const Request& request, Response& response,
                                 const ConnectionInfo& connection) const {
    try {
        const Json accepted(
            Json::Object{{string(m_work.id_key), Json(m_work.post(request.body()))}});

        response.answer(Status::Accepted, json_content_type, accepted.to_string());
    } catch (const invalid_argument& error) {
        Refusals::answer_invalid(Problem::Type::InvalidRequest, error, request, connection,
                                 response);
    }
}

} // namespace config
