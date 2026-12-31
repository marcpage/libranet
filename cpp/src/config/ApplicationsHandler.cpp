#include "ApplicationsHandler.hpp"

#include <initializer_list>
#include <stdexcept>
#include <string>
#include <string_view>

#include "app/Registry.hpp"
#include "http/MediaTypes.hpp"
#include "http/Methods.hpp"
#include "http/Problem.hpp"
#include "http/Request.hpp"
#include "http/Response.hpp"
#include "http/ResponseCode.hpp"
#include "http/Url.hpp"
#include "logger/Logger.hpp"
#include "storage/Identifier.hpp"
#include "types/Converter.hpp"
#include "types/Json.hpp"
#include "web/ConnectionInfo.hpp"
#include "web/Refusals.hpp"

using app::Registry;
using config::ApplicationsHandler;
using http::delete_method;
using http::get_method;
using http::json_content_type;
using http::patch_method;
using http::post_method;
using http::Problem;
using http::Request;
using http::Response;
using http::ResponseCode;
using http::Url;
using std::initializer_list;
using std::invalid_argument;
using std::string;
using std::string_view;
using storage::Identifier;
using types::Converter;
using types::Json;
using web::ConnectionInfo;
using web::Refusals;

namespace {

using Status = ResponseCode::Status;

// The methods the list takes, and an application's own path, as Allow names
// them.
constexpr initializer_list<string_view> list_methods{get_method, post_method};
constexpr initializer_list<string_view> application_methods{patch_method, delete_method};

constexpr char separator = '/';

constexpr string_view name_key = "name";
constexpr string_view bundle_key = "bundle";
constexpr string_view trusted_key = "trusted";

// Registers the application body names, and gives it as registered. Throws
// invalid_argument for one that names none that can be.
Json add(Registry& registry, string_view body) {
    const auto asked = Json::parse(body);
    const auto* const name = asked.find(name_key);
    const auto* const bundle = asked.find(bundle_key);

    if (nullptr == name || !name->is_string() || nullptr == bundle || !bundle->is_string()) {
        throw invalid_argument("An application must be a JSON object whose \"" + string(name_key)
                               + "\" and \"" + string(bundle_key) + "\" are strings");
    }

    const auto identifier = Identifier::parse(bundle->string());

    registry.add(name->string(), identifier);
    lInfo << "Registered the application" << name->string() << "from" << identifier.to_string();
    return Json::Object{
        {string(name_key), Converter::lower_case(name->string())},
        {string(bundle_key), identifier.to_string()},
    };
}

// Whether body asks for an application to be trusted. Throws invalid_argument
// for one that does not say.
bool asks_for_trust(string_view body) {
    const auto asked = Json::parse(body);
    const auto* const trusted = asked.find(trusted_key);

    if (nullptr == trusted || !trusted->is_boolean()) {
        throw invalid_argument("An application's trust must be {\"" + string(trusted_key)
                               + "\": true} or false");
    }

    return trusted->boolean();
}

// Answers request, for the list of the applications.
void answer_list(Registry& registry, const Request& request, Response& response,
                 const ConnectionInfo& connection) {
    if (get_method == request.method()) {
        response.answer(Status::Ok, json_content_type,
                        Registry::to_json(registry.applications()).to_string());
    } else if (post_method != request.method()) {
        Problem::answer_method_not_allowed(request, list_methods, response);
    } else if (Refusals::accept_json_or_answer(request, connection, response)) {
        response.answer(Status::Ok, json_content_type, add(registry, request.body()).to_string());
    }
}

// Answers whether a change was made to the application named: it was not when
// none is registered.
void answer_change(bool is_changed, Response& response) {
    if (!is_changed) {
        Problem(Status::NotFound, "No application of this name is registered.").answer(response);
        return;
    }

    response.set_status_code(Status::NoContent);
}

// Answers request, for the path of the application named.
void answer_application(Registry& registry, const string& name, const Request& request,
                        Response& response, const ConnectionInfo& connection) {
    if (delete_method == request.method()) {
        const auto is_removed = registry.remove(name);

        if (is_removed) {
            lInfo << "Removed the application" << name;
        }

        answer_change(is_removed, response);
    } else if (patch_method != request.method()) {
        Problem::answer_method_not_allowed(request, application_methods, response);
    } else if (Refusals::accept_json_or_answer(request, connection, response)) {
        const auto new_trusted = asks_for_trust(request.body());
        const auto is_set = registry.set_trusted(name, new_trusted);

        if (is_set) {
            lInfo << (new_trusted ? "Trusted" : "Stopped trusting") << "the application" << name;
        }

        answer_change(is_set, response);
    }
}

// Answers request by its path. Throws invalid_argument for a body that cannot
// be used.
void answer_path(Registry& registry, const Request& request, Response& response,
                 const ConnectionInfo& connection) {
    if (ApplicationsHandler::path == request.path()) {
        answer_list(registry, request, response, connection);
        return;
    }

    const auto segment = request.path_after(string(ApplicationsHandler::path) + separator);

    if (!segment || segment->empty() || string_view::npos != segment->find(separator)) {
        Problem::answer_not_found(response);
        return;
    }

    answer_application(registry, Url::decode(*segment, Url::EncodeContext::UriComponent), request,
                       response, connection);
}

} // namespace

namespace config {

ApplicationsHandler::ApplicationsHandler(Registry& registry)
    : m_registry(&registry) {}

void ApplicationsHandler::operator()(const Request& request, Response& response,
                                     const ConnectionInfo& connection) const {
    try {
        answer_path(*m_registry, request, response, connection);
    } catch (const invalid_argument& error) {
        Refusals::answer(Problem(Problem::Type::InvalidRequest, Status::BadRequest, error.what()),
                         request, connection, response);
    } catch (const Registry::Unreadable& error) {
        lErr << "Could not answer" << Refusals::description_of(request, connection)
             << error.what();
        Problem(Status::InternalServerError, error.what()).answer(response);
    }
}

} // namespace config
