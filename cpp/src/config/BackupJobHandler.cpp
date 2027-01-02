#include "BackupJobHandler.hpp"

#include <optional>
#include <string>
#include <string_view>

#include "BackupReports.hpp"
#include "http/MediaTypes.hpp"
#include "http/Methods.hpp"
#include "http/Problem.hpp"
#include "http/Request.hpp"
#include "http/Response.hpp"
#include "http/ResponseCode.hpp"
#include "logger/Logger.hpp"
#include "msg/Channel.hpp"
#include "protocol/BackupMembers.hpp"
#include "protocol/JobRemoved.hpp"
#include "protocol/LocalPath.hpp"
#include "protocol/RunRequested.hpp"
#include "types/Json.hpp"
#include "web/ConnectionInfo.hpp"
#include "web/Refusals.hpp"

using config::BackupJobHandler;
using config::BackupReports;
using http::delete_method;
using http::json_content_type;
using http::post_method;
using http::Problem;
using http::Request;
using http::Response;
using http::ResponseCode;
using msg::Channel;
using protocol::job_id_member;
using protocol::JobRemoved;
using protocol::LocalPath;
using protocol::RunRequested;
using std::string;
using std::string_view;
using types::Json;
using web::ConnectionInfo;
using web::Refusals;

namespace {

using Status = ResponseCode::Status;

// What follows a job's path in the path that runs it.
constexpr string_view run_suffix = "/run";

// Posts asked, for the backup work to do.
template<typename Asked>
void post(const Asked& asked) {
    lInfo << "Asked for" << string(asked);
    Channel::post(asked);
}

} // namespace

namespace config {

BackupJobHandler::BackupJobHandler(const BackupReports& reports)
    : m_reports(&reports) {}

void BackupJobHandler::operator()(const Request& request, Response& response,
                                  const ConnectionInfo& connection) const {
    const auto named = request.path_after(path).value_or("");
    const auto suffix_at = named.find('/');
    const auto is_run = string_view::npos != suffix_at;
    const auto job_id = LocalPath::try_parse_request_id(named.substr(0, suffix_at));

    if (!job_id || (is_run && run_suffix != named.substr(suffix_at))) {
        Problem::answer_not_found(response);
        return;
    }

    const auto method = is_run ? post_method : delete_method;

    if (method != request.method()) {
        Problem::answer_method_not_allowed(request, {method}, response);
        return;
    }

    const auto report = m_reports->jobs();

    if (report && report->error) {
        Refusals::answer(Problem(Status::InternalServerError, *report->error), request, connection,
                         response);
        return;
    }

    if (is_run) {
        post(RunRequested{*job_id});
    } else {
        post(JobRemoved{*job_id});
    }

    response.answer(Status::Accepted, json_content_type,
                    Json(Json::Object{{job_id_member, Json(*job_id)}}).to_string());
}

} // namespace config
