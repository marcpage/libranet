#include "ApplicationsHandler.hpp"

#include <string>
#include <string_view>
#include <utility>

#include "app/Registry.hpp"
#include "http/Problem.hpp"
#include "http/Request.hpp"
#include "http/Response.hpp"
#include "http/ResponseCode.hpp"
#include "logger/Logger.hpp"
#include "types/Constants.hpp"
#include "types/Json.hpp"
#include "web/ConnectionInfo.hpp"

using app::Registry;
using http::Problem;
using http::Request;
using http::Response;
using std::string;
using std::string_view;
using types::applications_path;
using types::Json;
using types::json_content_type;
using web::ConnectionInfo;

namespace {

using Status = http::ResponseCode::Status;

// The methods /data/applications takes, as Allow names them.
constexpr string_view allowed_methods = "GET";

// HTTP API §13.4.
Json list_of(const Registry& registry) {
    Json::Object bundles;
    Json::Array trusted;

    for (const auto& [name, application] : registry.applications()) {
        bundles[name] = application.bundle.to_string();

        if (application.is_trusted) {
            trusted.emplace_back(name);
        }
    }

    return Json::Object{{"applications", std::move(bundles)}, {"trusted", std::move(trusted)}};
}

} // namespace

namespace api {

ApplicationsHandler::ApplicationsHandler(const Registry& registry)
    : m_registry(&registry), m_pages(registry) {}

void ApplicationsHandler::operator()(const Request& request, Response& response,
                                     const ConnectionInfo& connection) const {
    if (request.path() != applications_path) {
        Problem::answer_not_found(response);
        return;
    }

    if ("GET" != request.method()) {
        Problem::answer_method_not_allowed(request, allowed_methods, response);
        return;
    }

    if (auto refusal = m_pages.refusal(request)) {
        lDebug << "Refused" << request.method() << request.path() << "from"
               << connection.remote_address().to_string() + ":" << *refusal;
        Problem(Status::Forbidden, std::move(*refusal)).answer(response);
        return;
    }

    response.set_status_code(Status::Ok);
    response.headers().set("Content-Type", string(json_content_type));
    response.set_body(list_of(*m_registry).dump());
}

} // namespace api
