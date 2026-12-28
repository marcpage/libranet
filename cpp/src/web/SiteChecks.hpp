#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "ConnectionInfo.hpp"
#include "http/Request.hpp"

namespace web {

// The checks that keep other sites' pages out of what only this machine is
// served (HttpApi §2.3.3, §2.4). A request from no browser passes.
class SiteChecks {
public:
    // The header a request is refused for, which is Host, Origin, or
    // Sec-Fetch-Site, and why.
    struct Refusal {
        std::string_view header;
        std::string reason;
    };


    // hosts are shell-style patterns (network.config_hosts), matched whatever
    // their case, an IPv6 address without brackets. resource_name
    // names what is checked in a refusal, as "/config". Throws
    // std::invalid_argument for a host holding a NUL, and std::system_error if
    // this machine's name cannot be read.
    SiteChecks(std::vector<std::string> hosts, std::string resource_name);

    // host_refusal(), or else page_refusal().
    [[nodiscard]] std::optional<Refusal> refusal(const http::Request& request,
                                                 const ConnectionInfo& connection) const;
    // Unless Host is not sent, names a host served as, or names the address
    // connection reached.
    [[nodiscard]] std::optional<Refusal> host_refusal(const http::Request& request,
                                                      const ConnectionInfo& connection) const;
    // By Sec-Fetch-Site where it is sent, and by Origin where it is not.
    [[nodiscard]] std::optional<Refusal> page_refusal(const http::Request& request) const;
    // Whether the host authority names is one of hosts, or this machine's
    // own name, whatever its port.
    [[nodiscard]] bool is_served_host(std::string_view authority) const;

private:
    std::vector<std::string> m_hosts; // In lower case
    std::string m_machine_name;       // In lower case
    std::string m_resource_name;
};

} // namespace web
