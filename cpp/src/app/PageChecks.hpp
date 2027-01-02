#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "OwnPages.hpp"
#include "http/Problem.hpp"
#include "http/Request.hpp"
#include "web/ConnectionInfo.hpp"
#include "web/SiteChecks.hpp"

namespace app {

// Why an endpoint meant for the node's own pages does not serve a request
// (HttpApi §2.3.3, §2.4, §2.5).
class PageChecks {
public:
    // hosts are those a client on this machine may ask at
    // (network.config_hosts). resource_name names what is served in a refusal,
    // as "Making a drop". Throws as web::SiteChecks does.
    PageChecks(OwnPages pages, std::vector<std::string> hosts, std::string resource_name);

    // Each is what to answer request with, on connection, or nothing when it
    // may be served. A refusal has been logged. Each but local_refusal() throws
    // Registry::Unreadable.

    // Unless it is from a page of the node, on any machine. Host may name
    // anything, as a client elsewhere has names of its own for the node
    // (§9.6).
    [[nodiscard]] std::optional<http::Problem>
    any_client_refusal(const http::Request& request, const web::ConnectionInfo& connection) const;
    // Unless it is from a page of a trusted application, on this machine.
    [[nodiscard]] std::optional<http::Problem>
    trusted_refusal(const http::Request& request, const web::ConnectionInfo& connection) const;

    // For an endpoint that needs only part of the above.

    // Unless it is from this machine, from no other site's page, and its body,
    // if any, is said to be JSON.
    [[nodiscard]] std::optional<http::Problem>
    local_refusal(const http::Request& request, const web::ConnectionInfo& connection) const;
    // Unless it is from a page of application, whatever the name's case.
    [[nodiscard]] std::optional<http::Problem>
    application_refusal(const http::Request& request, const web::ConnectionInfo& connection,
                        std::string_view application) const;

private:
    OwnPages m_pages;
    web::SiteChecks m_checks;
    std::string m_resource_name;
};

} // namespace app
