#include "ClientHandler.hpp"

#include <string>
#include <utility>

#include "app/OwnPages.hpp"
#include "http/ApiPaths.hpp"
#include "http/MediaTypes.hpp"
#include "http/Methods.hpp"
#include "http/Problem.hpp"
#include "http/Request.hpp"
#include "http/Response.hpp"
#include "http/ResponseCode.hpp"
#include "logger/Logger.hpp"
#include "types/Json.hpp"
#include "web/ConnectionInfo.hpp"

using app::OwnPages;
using http::client_path;
using http::get_method;
using http::json_content_type;
using http::Problem;
using http::Request;
using http::Response;
using http::ResponseCode;
using types::Json;
using web::ConnectionInfo;

namespace {

using Status = ResponseCode::Status;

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

    if (get_method != request.method()) {
        Problem::answer_method_not_allowed(request, {get_method}, response);
        return;
    }

    if (auto refusal = m_pages.refusal(request)) {
        lWarn << "Refused" << request.method() << request.path() << "from"
              << connection.remote_address().to_string() + ":" << *refusal;
        Problem(Status::Forbidden, std::move(*refusal)).answer(response);
        return;
    }

    response.answer(Status::Ok, json_content_type,
                    Json(Json::Object{{"local", connection.has_local_client()}}).to_string());
}

} // namespace api
