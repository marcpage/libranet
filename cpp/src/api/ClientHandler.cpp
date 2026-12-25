#include "ClientHandler.hpp"

#include <string>
#include <utility>

#include "app/OwnPages.hpp"
#include "http/Problem.hpp"
#include "http/Request.hpp"
#include "http/Response.hpp"
#include "http/ResponseCode.hpp"
#include "logger/Logger.hpp"
#include "types/Constants.hpp"
#include "types/Json.hpp"
#include "web/ConnectionInfo.hpp"

using app::OwnPages;
using http::Problem;
using http::Request;
using http::Response;
using std::string;
using types::client_path;
using types::Json;
using types::json_content_type;
using web::ConnectionInfo;

namespace {

using Status = http::ResponseCode::Status;

} // namespace

namespace api {

ClientHandler::ClientHandler(OwnPages pages)
    : m_pages(pages) {}

void ClientHandler::operator()(const Request& request, Response& response,
                               const ConnectionInfo& connection) const {
    if (request.path() != client_path) {
        Problem::answer_not_found(response);
        return;
    }

    if ("GET" != request.method()) {
        Problem::answer_method_not_allowed(request, "GET", response);
        return;
    }

    if (auto refusal = m_pages.refusal(request)) {
        lWarn << "Refused" << request.method() << request.path() << "from"
              << connection.remote_address().to_string() + ":" << *refusal;
        Problem(Status::Forbidden, std::move(*refusal)).answer(response);
        return;
    }

    response.set_status_code(Status::Ok);
    response.headers().set("Content-Type", string(json_content_type));
    response.set_body(Json(Json::Object{{"local", connection.has_local_client()}}).dump());
}

} // namespace api
