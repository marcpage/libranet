#include "ApplicationsHandler.hpp"

#include <string>
#include <utility>

#include "app/Registry.hpp"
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
#include "web/Refusals.hpp"

using app::Registry;
using http::applications_path;
using http::get_method;
using http::json_content_type;
using http::Problem;
using http::Request;
using http::Response;
using http::ResponseCode;
using types::Json;
using web::ConnectionInfo;
using web::Refusals;

namespace {

using Status = ResponseCode::Status;

// HttpApi §13.4.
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
    if (!Problem::accept_or_answer(applications_path, request, get_method, response)) {
        return;
    }

    if (auto refusal = m_pages.refusal(request)) {
        lDebug << "Refused" << Refusals::description_of(request, connection) << *refusal;
        Problem(Status::Forbidden, std::move(*refusal)).answer(response);
        return;
    }

    response.answer(Status::Ok, json_content_type, list_of(*m_registry).to_string());
}

} // namespace api
