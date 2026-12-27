#pragma once

#if defined(__linux__) || defined(__APPLE__)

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

} // namespace net

#endif // __linux__ || __APPLE__
