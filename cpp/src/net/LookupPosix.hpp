#pragma once

#include <array>
#include <memory>
#include <string>

#include <ifaddrs.h>
#include <netdb.h>
#include <sys/socket.h>

namespace net {

// Frees what getaddrinfo() returned.
struct AddrInfoDeleter {
    void operator()(addrinfo* value) const noexcept;
};

using AddrInfoPtr = std::unique_ptr<addrinfo, AddrInfoDeleter>;

// Frees what getifaddrs() returned.
struct IfAddrsDeleter {
    void operator()(ifaddrs* value) const noexcept;
};

using IfAddrsPtr = std::unique_ptr<ifaddrs, IfAddrsDeleter>;

// What getnameinfo() says of a socket's address.
struct NameInfo {
    // As gai_strerror() takes it: 0, or why host and service are empty.
    int error = 0;
    std::string host;
    std::string service;

    // flags are getnameinfo()'s: unless told otherwise, both are numbers.
    [[nodiscard]] static NameInfo of(const sockaddr* address, socklen_t length,
                                     int flags = NI_NUMERICHOST | NI_NUMERICSERV);
};

inline void AddrInfoDeleter::operator()(addrinfo* value) const noexcept {
    ::freeaddrinfo(value);
}

inline void IfAddrsDeleter::operator()(ifaddrs* value) const noexcept {
    ::freeifaddrs(value);
}

inline NameInfo NameInfo::of(const sockaddr* address, socklen_t length, int flags) {
    std::array<char, NI_MAXHOST> host{};
    std::array<char, NI_MAXSERV> service{};

    const auto error = ::getnameinfo(address, length,
                                     host.data(), static_cast<socklen_t>(host.size()),
                                     service.data(), static_cast<socklen_t>(service.size()),
                                     flags);

    if (error != 0) {
        return {error, {}, {}};
    }

    return {error, host.data(), service.data()};
}

} // namespace net
