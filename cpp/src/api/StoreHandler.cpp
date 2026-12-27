#include "StoreHandler.hpp"

#include <algorithm>
#include <initializer_list>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "app/OwnPages.hpp"
#include "app/Store.hpp"
#include "http/ApiPaths.hpp"
#include "http/HeaderNames.hpp"
#include "http/MediaTypes.hpp"
#include "http/Methods.hpp"
#include "http/Problem.hpp"
#include "http/Request.hpp"
#include "http/Response.hpp"
#include "http/ResponseCode.hpp"
#include "http/Url.hpp"
#include "logger/Logger.hpp"
#include "types/Converter.hpp"
#include "types/Json.hpp"
#include "web/ConnectionInfo.hpp"
#include "web/SiteChecks.hpp"

using app::OwnPages;
using app::Store;
using http::cache_control_header;
using http::content_type_header;
using http::delete_method;
using http::etag_header;
using http::get_method;
using http::if_match_header;
using http::json_content_type;
using http::Problem;
using http::put_method;
using http::Request;
using http::Response;
using http::ResponseCode;
using http::store_path_prefix;
using http::Url;
using std::initializer_list;
using std::invalid_argument;
using std::min;
using std::nullopt;
using std::optional;
using std::runtime_error;
using std::string;
using std::string_view;
using std::vector;
using types::Converter;
using types::Json;
using web::ConnectionInfo;
using web::SiteChecks;

namespace {

using Status = ResponseCode::Status;

// The methods a store takes, and a value in one, as Allow names them.
constexpr initializer_list<string_view> store_methods{get_method};
constexpr initializer_list<string_view> value_methods{get_method, put_method, delete_method};

// What only a client on this machine is served, as a refusal names it.
constexpr auto changing = "Changing an application's store";

// A store, or the value it keeps under key.
struct Target {
    string application;
    optional<string> key;
};

// The name one segment of a path gives, or nothing when it gives none, as when
// it does not encode UTF-8.
optional<string> name_in(string_view segment) {
    auto name = Url::decode(segment, Url::EncodeContext::UriComponent);

    if (name.empty() || string_view::npos != segment.find('/') || !Converter::is_utf8(name)) {
        return nullopt;
    }

    return name;
}

// What path, /data/store/{application} or that and /{key}, names; or nothing
// for any other. The Chaos page's name is reserved, so it has no store.
optional<Target> target_of(string_view path) {
    if (path.substr(0, store_path_prefix.size()) != store_path_prefix) {
        return nullopt;
    }

    const auto names = path.substr(store_path_prefix.size());
    const auto slash = names.find('/');
    const auto application = name_in(names.substr(0, slash));

    if (!application || OwnPages::chaos_name == Converter::lower_case(*application)) {
        return nullopt;
    }

    if (string_view::npos == slash) {
        return Target{*application, nullopt};
    }

    const auto key = name_in(names.substr(slash + 1));

    if (!key) {
        return nullopt;
    }

    return Target{*application, key};
}

// request, and who sent it on connection, as a refusal is logged.
string description_of(const Request& request, const ConnectionInfo& connection) {
    return string(request.method()) + " " + string(request.uri()) + " from "
           + connection.remote_address().to_string() + ":";
}

// Answers request, on connection, with problem, which says why it is refused.
void refuse(const Problem& problem, const Request& request, const ConnectionInfo& connection,
            Response& response) {
    lDebug << "Refused" << description_of(request, connection) << problem.detail();
    problem.answer(response);
}

bool is_change(const Request& request) {
    return put_method == request.method() || delete_method == request.method();
}

// Whether request says its body is JSON, whatever parameters follow the type.
bool carries_json(const Request& request) {
    const auto field = request.headers().get(content_type_header, "");
    const auto media_type = Converter::trimmed(field.substr(0, field.find(';')));

    return Converter::lower_case(media_type) == json_content_type;
}

// Why a change is not made for request, on connection, as from a client
// elsewhere or, as checks say, from another site's page (HttpApi §2.4); or
// nothing when it may be. A page of another site can send a form's types
// without asking this node first, and JSON it cannot.
optional<Problem> change_refusal(const SiteChecks& checks, const Request& request,
                                 const ConnectionInfo& connection) {
    if (!connection.has_local_client()) {
        lDebug << "Refused" << description_of(request, connection)
               << "not a client on this machine";
        return Problem(Status::Forbidden,
                       string(changing) + " is served only to clients on this machine.");
    }

    if (const auto refused = checks.refusal(request, connection)) {
        lWarn << "Refused" << description_of(request, connection) << refused->reason;
        return Problem(Status::Forbidden, refused->reason);
    }

    if (!request.body().empty() && !carries_json(request)) {
        lDebug << "Refused" << description_of(request, connection)
               << "its body is not said to be JSON";
        return Problem(Status::UnsupportedMediaType, "A request body's Content-Type must be "
                                                         + string(json_content_type) + ".");
    }

    return nullopt;
}

// Why request, on connection, for application's store, is not served; or
// nothing when it is.
optional<Problem> refusal(const SiteChecks& checks, const OwnPages& pages,
                          const string& application, const Request& request,
                          const ConnectionInfo& connection) {
    if (is_change(request)) {
        if (auto refused = change_refusal(checks, request, connection)) {
            return refused;
        }
    }

    if (const auto refused = pages.application_refusal(request, application)) {
        lWarn << "Refused" << description_of(request, connection) << *refused;
        return Problem(Status::Forbidden, *refused);
    }

    return nullopt;
}

// The tags If-Match lists, or nothing when request sends none (RFC 9110
// §13.1.1). "*" is any value's only when it is all that is sent.
optional<Store::ETags> asked_etags(const Request& request) {
    const auto field = request.headers().get(if_match_header);

    if (!field) {
        return nullopt;
    }

    auto left = Converter::trimmed(*field);

    if (Store::any_etag == left) {
        return Store::ETags{string(left)};
    }

    Store::ETags etags;

    while (!left.empty()) {
        const auto tag = left.substr(0, left.find(','));

        etags.emplace(Converter::trimmed(tag));
        left.remove_prefix(min(tag.size() + 1, left.size()));
    }

    etags.erase(string(Store::any_etag));
    return etags;
}

// Answers with value, which may have changed by the next time it is asked for
// (HttpApi §20).
void answer_json(const Json& value, Response& response) {
    response.answer(Status::Ok, json_content_type, value.dump());
    response.headers().set(cache_control_header, "no-cache");
}

void answer_not_held(Response& response) {
    Problem(Status::NotFound, "This application keeps no value under this key.").answer(response);
}

void answer_value(const Store& store, const Store::Place& place, Response& response) {
    const auto values = store.values(place.application);
    const auto held = values.find(place.key);

    if (values.end() == held) {
        answer_not_held(response);
        return;
    }

    answer_json(held->second, response);
    response.headers().set(etag_header, Store::etag(held->second));
}

// With no ETag, as the value is not kept as it was sent (RFC 9110 §9.3.4).
void put_value(Store& store, const Store::Place& place, const Request& request,
               Response& response) {
    const auto was_held = store.put(place, Json::parse(request.body()), asked_etags(request));

    response.set_status_code(was_held ? Status::NoContent : Status::Created);
}

void remove_value(Store& store, const Store::Place& place, const Request& request,
                  Response& response) {
    if (store.remove(place, asked_etags(request))) {
        response.set_status_code(Status::NoContent);
    } else {
        answer_not_held(response);
    }
}

// Throws what store throws, and invalid_argument for a body that is not JSON.
void serve(Store& store, const Target& target, const Request& request, Response& response) {
    const auto method = request.method();

    if (!target.key) {
        if (get_method == method) {
            answer_json(Json::Object{{"values", store.values(target.application)}}, response);
        } else {
            Problem::answer_method_not_allowed(request, store_methods, response);
        }

        return;
    }

    const Store::Place place{target.application, *target.key};

    if (get_method == method) {
        answer_value(store, place, response);
    } else if (put_method == method) {
        put_value(store, place, request, response);
    } else if (delete_method == method) {
        remove_value(store, place, request, response);
    } else {
        Problem::answer_method_not_allowed(request, value_methods, response);
    }
}

} // namespace

namespace api {

StoreHandler::StoreHandler(Store& store, OwnPages pages, vector<string> hosts)
    : m_store(&store)
    , m_pages(pages)
    , m_checks(std::move(hosts), changing) {}

void StoreHandler::operator()(const Request& request, Response& response,
                              const ConnectionInfo& connection) const {
    const auto target = target_of(request.path());

    if (!target) {
        Problem::answer_not_found(response);
        return;
    }

    if (const auto refused =
            refusal(m_checks, m_pages, target->application, request, connection)) {
        refused->answer(response);
        return;
    }

    try {
        serve(*m_store, *target, request, response);
    } catch (const Store::Changed& error) {
        refuse(Problem(Status::PreconditionFailed, error.what()), request, connection, response);
    } catch (const Store::TooLarge& error) {
        refuse(Problem(Problem::Type::ContentTooLarge, Status::PayloadTooLarge, error.what()),
               request, connection, response);
    } catch (const invalid_argument& error) {
        refuse(Problem(Problem::Type::InvalidRequest, Status::BadRequest, error.what()), request,
               connection, response);
    } catch (const runtime_error& error) {
        // Not said in the answer, as it names the file, and any client may
        // ask.
        lErr << "Could not answer" << description_of(request, connection) << error.what();
        Problem(Status::InternalServerError, "This application's store cannot be used.")
            .answer(response);
    }
}

} // namespace api
