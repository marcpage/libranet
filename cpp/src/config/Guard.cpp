#include "Guard.hpp"

#include <array>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "Credential.hpp"
#include "http/ApiPaths.hpp"
#include "http/BasicCredentials.hpp"
#include "http/HeaderNames.hpp"
#include "http/Headers.hpp"
#include "http/Methods.hpp"
#include "http/Problem.hpp"
#include "http/Request.hpp"
#include "http/Response.hpp"
#include "http/ResponseCode.hpp"
#include "http/Url.hpp"
#include "logger/Logger.hpp"
#include "types/Converter.hpp"
#include "web/ConnectionInfo.hpp"
#include "web/RefererPage.hpp"
#include "web/SiteChecks.hpp"

using config::Credential;
using config::Guard;
using http::access_control_allow_credentials_header;
using http::access_control_allow_headers_header;
using http::access_control_allow_methods_header;
using http::access_control_allow_origin_header;
using http::access_control_allow_private_network_header;
using http::access_control_expose_headers_header;
using http::access_control_max_age_header;
using http::authorization_header;
using http::BasicCredentials;
using http::config_api_path;
using http::config_path;
using http::content_security_policy_header;
using http::get_method;
using http::Headers;
using http::Problem;
using http::referer_header;
using http::Request;
using http::Response;
using http::ResponseCode;
using http::sec_fetch_dest_header;
using http::sec_fetch_mode_header;
using http::sec_fetch_site_header;
using http::Url;
using http::www_authenticate_header;
using std::array;
using std::invalid_argument;
using std::nullopt;
using std::optional;
using std::string;
using std::string_view;
using std::vector;
using types::Converter;
using web::ConnectionInfo;
using web::RefererPage;
using web::SiteChecks;

namespace {

using Handler = Guard::Handler;
using Status = ResponseCode::Status;

// What a browser sends with a page another page of the same site opens in a
// window of its own (W3C Fetch Metadata Request Headers): a page of the same
// site, not of the same origin; a page loaded, not a script's request; and
// into a window, not a frame, where another page could draw over it.
// Sec-Fetch-User, which says the person using the browser asked for it, is
// not among them, as WebKit never sends it.
constexpr string_view same_site = "same-site";
constexpr string_view navigate = "navigate";
constexpr string_view document = "document";

// The headers that grant another origin's page a request of /config (the
// WHATWG Fetch Standard's CORS protocol, and W3C Private Network Access),
// none of which a /config answer carries (HttpApi §2.3.3).
constexpr array cross_origin_grants{
    access_control_allow_origin_header,
    access_control_allow_credentials_header,
    access_control_allow_methods_header,
    access_control_allow_headers_header,
    access_control_expose_headers_header,
    access_control_max_age_header,
    access_control_allow_private_network_header,
};

// Whether request names /config/api, or what is beneath it.
bool names_config_api(const Request& request) {
    return Url::is_at_or_beneath(
        Url::decode(request.path(), Url::EncodeContext::UriComponent), config_api_path);
}

// Whether path, percent-decoded, is a page of /config: /config, or a path
// beneath it outside /config/api (HttpApi §2.5).
bool is_config_page(string_view path) {
    return Url::is_at_or_beneath(path, config_path)
           && !Url::is_at_or_beneath(path, config_api_path);
}

// Whether request's header name says value, whatever its case and the
// whitespace around it.
bool says(const Request& request, string_view name, string_view value) {
    const auto said = request.headers().get(name);

    return said && value == Converter::lower_case(Headers::trim_whitespace(*said));
}

// Whether request is for a page of /config that a page of the same site, such
// as the root application's on the main port, opens in a window of its own: a
// GET outside /config/api (HttpApi §2.3.3). The page that opens it is of
// another origin, which can neither read it nor drive it.
bool is_opened_from_same_site(const Request& request) {
    return get_method == request.method() && !names_config_api(request)
           && says(request, sec_fetch_site_header, same_site)
           && says(request, sec_fetch_mode_header, navigate)
           && says(request, sec_fetch_dest_header, document);
}

// A refusal of a request beneath /config/api, for reason.
SiteChecks::Refusal referer_refused(const string& reason) {
    auto detail = "/config/api is served only to the /config application's pages" + reason;

    return {referer_header, std::move(detail)};
}

// Why request, beneath /config/api, is from no page of /config, as its
// Referer names it at the host and port its Host names (HttpApi §2.5); or
// nothing, when it is from one.
optional<SiteChecks::Refusal> referer_refusal(const Request& request) {
    try {
        if (is_config_page(RefererPage::of(request).path())) {
            return nullopt;
        }
    } catch (const invalid_argument& error) {
        // It names no page of this node's.
        return referer_refused(": " + string(error.what()) + ".");
    }

    return referer_refused("; the Referer names a page outside it.");
}

// Has response carry Guard::policy, and no header granting another origin's
// page a request (HttpApi §2.3.3).
void keep_to_own_origin(Response& response) {
    auto& headers = response.headers();

    for (const auto name : cross_origin_grants) {
        headers.remove(name);
    }

    headers.set(content_security_policy_header, Guard::policy);
}

// Answers 403 for a request from a client elsewhere (HttpApi §2.3).
void refuse_elsewhere(Response& response) {
    Problem(Status::Forbidden, "/config is served only to clients on this machine.")
        .answer(response);
}

// Answers 401, with the challenge that has a browser ask for a username and
// password (RFC 7617 §2, §2.1).
void challenge(Response& response) {
    Problem(Problem::Type::CredentialRequired, Status::Unauthorized,
            "/config requires the username and password this node captured.")
        .answer(response);
    response.headers().set(www_authenticate_header,
                           R"(Basic realm=")" + string(Guard::realm) + R"(", charset="UTF-8")");
}

// Why request is taken to be another site's page's, as checks say, or no page
// of /config's when it is beneath /config/api; or nothing, when it is neither
// (HttpApi §2.3.3, §2.5). A page another page of the same site opens passes
// the checks the rest must, but for Host's.
optional<SiteChecks::Refusal> refusal(const SiteChecks& checks, const Request& request,
                                      const ConnectionInfo& connection) {
    if (auto refused = checks.host_refusal(request, connection)) {
        return refused;
    }

    if (is_opened_from_same_site(request)) {
        return nullopt;
    }

    if (auto refused = checks.page_refusal(request)) {
        return refused;
    }

    return names_config_api(request) ? referer_refusal(request) : nullopt;
}

// Whether request gives credential, capturing it when there is none yet. A
// field that cannot be read gives none, so that it never captures one.
bool authenticates(const Credential& credential, const Request& request) {
    const auto field = request.headers().get(authorization_header);

    if (!field) {
        return false;
    }

    const auto credentials = BasicCredentials::parse(*field);

    return credentials && credential.authenticate(credentials->user_pass());
}

// Has handler answer request, if it is from a client on this machine, from
// none of another site's pages, as checks say, and gives credential.
void serve(const Credential& credential, const SiteChecks& checks, const Handler& handler,
           const Request& request, Response& response, ConnectionInfo& connection) {
    if (!connection.has_local_client()) {
        lDebug << "Refused" << request.method() << request.uri() << "from"
               << connection.remote_address().to_string() + ":"
               << "not a client on this machine";
        refuse_elsewhere(response);
        return;
    }

    if (auto refused = refusal(checks, request, connection)) {
        lWarn << "Refused" << request.method() << request.uri() << "for its" << refused->header
              << "header:" << refused->reason;
        Problem(Status::Forbidden, std::move(refused->reason)).answer(response);
        return;
    }

    if (!authenticates(credential, request)) {
        challenge(response);
        return;
    }

    handler(request, response, connection);
}

} // namespace

namespace config {

Guard::Guard(Credential credential, vector<string> hosts)
    : m_credential(std::move(credential))
    , m_checks(std::move(hosts), string(config_path)) {}

Guard::Handler Guard::in_front_of(Handler handler) const {
    return [credential = m_credential, checks = m_checks, handler = std::move(handler)](
               const Request& request, Response& response, ConnectionInfo& connection) {
        serve(credential, checks, handler, request, response, connection);
        keep_to_own_origin(response);
    };
}

} // namespace config
