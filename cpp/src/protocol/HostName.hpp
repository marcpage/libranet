#pragma once

#include <string_view>

namespace protocol {

// The hosts a node may be reached at (HttpApi §10.6).
class HostName {
public:
    // Whether host, as http::Url reads it, out of any brackets, is an IPv6
    // address, or a name or IPv4 address, of the characters RFC 3986 §2.3
    // leaves unreserved.
    [[nodiscard]] static bool is_host(std::string_view host);

    HostName() = delete;
    ~HostName() = delete;
    HostName(const HostName&) = delete;
    HostName& operator=(const HostName&) = delete;
    HostName(HostName&&) = delete;
    HostName& operator=(HostName&&) = delete;
};

} // namespace protocol
