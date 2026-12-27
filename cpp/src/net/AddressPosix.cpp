#if defined(__linux__) || defined(__APPLE__)

#include "Address.hpp"

#include <algorithm>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netdb.h>
#include <sys/socket.h>
#include <sys/types.h>

#include "LookupPosix.hpp"

using net::Address;
using net::AddrInfoPtr;
using net::IfAddrsPtr;
using net::NameInfo;
using std::find;
using std::runtime_error;
using std::string;
using std::string_view;
using std::to_string;
using std::vector;

namespace {

[[nodiscard]] AddrInfoPtr fetch_address_info(const string& host,
                                             Address::Port port) {
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC; // Allow IPv4 or IPv6
    hints.ai_socktype = SOCK_STREAM;

    addrinfo* result = nullptr;
    const auto port_text = to_string(port);

    const auto status = ::getaddrinfo(host.c_str(), port_text.c_str(), &hints, &result);

    if (status != 0) {
        throw runtime_error(string("Failed to resolve host: ")
                            + gai_strerror(status));
    }

    return AddrInfoPtr(result);
}

[[nodiscard]] string numeric_ip_of(const addrinfo* info) {
    return NameInfo::of(info->ai_addr, info->ai_addrlen).host;
}

[[nodiscard]] string reverse_dns_name_of(const addrinfo* info,
                                         const string& numeric_ip) {
    auto dns_name = NameInfo::of(info->ai_addr, info->ai_addrlen, NI_NUMERICSERV).host;

    if (dns_name == numeric_ip) {
        return {};
    }

    return dns_name;
}

void add_unique(string_view value, vector<string>& results) {
    if (!value.empty() && find(results.begin(), results.end(), value) == results.end()) {
        results.emplace_back(value);
    }
}

[[nodiscard]] IfAddrsPtr fetch_interface_addresses() {
    ifaddrs* interfaces = nullptr;

    if (-1 == ::getifaddrs(&interfaces)) {
        throw runtime_error("Failed to retrieve local network interfaces");
    }

    return IfAddrsPtr(interfaces);
}

[[nodiscard]] bool is_supported_socket_family(int family) {
    return AF_INET == family || AF_INET6 == family;
}

[[nodiscard]] socklen_t sockaddr_length_of(int family) {
    return (AF_INET == family) ? sizeof(sockaddr_in) : sizeof(sockaddr_in6);
}

[[nodiscard]] string extract_interface_ip(const ifaddrs* interface_entry) {
    const int family = interface_entry->ifa_addr->sa_family;

    if (!is_supported_socket_family(family)) {
        return {};
    }

    const auto address =
        NameInfo::of(interface_entry->ifa_addr, sockaddr_length_of(family)).host;

    // Strip IPv6 interface scope IDs (e.g., "%en0")
    return address.substr(0, address.find('%'));
}

} // namespace

namespace net {

vector<string> Address::resolve() const {
    vector<string> results;
    const auto addresses = fetch_address_info(m_host, m_port);

    for (const addrinfo* entry = addresses.get(); entry != nullptr; entry = entry->ai_next) {
        const auto numeric_ip = numeric_ip_of(entry);

        add_unique(numeric_ip, results);
        add_unique(reverse_dns_name_of(entry, numeric_ip), results);
    }

    return results;
}

vector<string> Address::local_addresses() {
    const auto interfaces = fetch_interface_addresses();
    vector<string> addresses;

    for (const ifaddrs* interface_entry = interfaces.get();
         interface_entry != nullptr;
         interface_entry = interface_entry->ifa_next) {
        if (nullptr == interface_entry->ifa_addr) {
            continue;
        }

        add_unique(extract_interface_ip(interface_entry), addresses);
    }

    return addresses;
}

} // namespace net

#endif // __linux__ || __APPLE__
