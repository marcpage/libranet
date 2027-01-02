#include "PageChecks.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "OwnPages.hpp"
#include "http/MediaTypes.hpp"
#include "http/Problem.hpp"
#include "http/Request.hpp"
#include "http/ResponseCode.hpp"
#include "logger/Logger.hpp"
#include "web/ConnectionInfo.hpp"
#include "web/Refusals.hpp"
#include "web/SiteChecks.hpp"

using app::OwnPages;
using app::PageChecks;
using http::json_content_type;
using http::Problem;
using http::Request;
using http::ResponseCode;
using std::nullopt;
using std::optional;
using std::string;
using std::string_view;
using std::vector;
using web::ConnectionInfo;
using web::Refusals;
using web::SiteChecks;

namespace {

using Status = ResponseCode::Status;

// The answer to request, on connection, when another site's page asks, as
// refused says, or when its body is not said to be JSON; or nothing otherwise.
// A page of another site can send a form's types without asking this node
// first, and JSON it cannot.
optional<Problem> site_refusal(const optional<SiteChecks::Refusal>& refused,
                               const Request& request, const ConnectionInfo& connection) {
    if (refused) {
        lWarn << "Refused" << Refusals::description_of(request, connection) << refused->reason;
        return Problem(Status::Forbidden, refused->reason);
    }

    if (!request.body().empty() && !request.carries_json()) {
        lDebug << "Refused" << Refusals::description_of(request, connection)
               << "its body is not said to be JSON";
        return Problem(Status::UnsupportedMediaType, "A request body's Content-Type must be "
                                                         + string(json_content_type) + ".");
    }

    return nullopt;
}

// The answer to request, on connection, when its page may not ask, as refused
// says; or nothing when it may.
optional<Problem> page_refusal(const optional<string>& refused, const Request& request,
                               const ConnectionInfo& connection) {
    if (!refused) {
        return nullopt;
    }

    lWarn << "Refused" << Refusals::description_of(request, connection) << *refused;
    return Problem(Status::Forbidden, *refused);
}

} // namespace

namespace app {

PageChecks::PageChecks(OwnPages pages, vector<string> hosts, string resource_name)
    : m_pages(pages)
    , m_checks(std::move(hosts), resource_name)
    , m_resource_name(std::move(resource_name)) {}

optional<Problem> PageChecks::any_client_refusal(const Request& request,
                                                 const ConnectionInfo& connection) const {
    if (auto refused = site_refusal(m_checks.page_refusal(request), request, connection)) {
        return refused;
    }

    return page_refusal(m_pages.refusal(request), request, connection);
}

optional<Problem> PageChecks::trusted_refusal(const Request& request,
                                              const ConnectionInfo& connection) const {
    if (auto refused = local_refusal(request, connection)) {
        return refused;
    }

    return page_refusal(m_pages.trusted_refusal(request), request, connection);
}

optional<Problem> PageChecks::local_refusal(const Request& request,
                                            const ConnectionInfo& connection) const {
    if (!connection.has_local_client()) {
        lDebug << "Refused" << Refusals::description_of(request, connection)
               << "not a client on this machine";
        return Problem(Status::Forbidden,
                       m_resource_name + " is served only to clients on this machine.");
    }

    return site_refusal(m_checks.refusal(request, connection), request, connection);
}

optional<Problem> PageChecks::application_refusal(const Request& request,
                                                  const ConnectionInfo& connection,
                                                  string_view application) const {
    return page_refusal(m_pages.application_refusal(request, application), request, connection);
}

} // namespace app
