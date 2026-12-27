#if defined(__linux__) || defined(__APPLE__)

#include "LookupPosix.hpp"

#include <array>

#include <ifaddrs.h>
#include <netdb.h>
#include <sys/socket.h>

using std::array;

namespace net {

void AddrInfoDeleter::operator()(addrinfo* value) const noexcept {
    ::freeaddrinfo(value);
}

void IfAddrsDeleter::operator()(ifaddrs* value) const noexcept {
    ::freeifaddrs(value);
}

NameInfo NameInfo::of(const sockaddr* address, socklen_t length, int flags) {
    array<char, NI_MAXHOST> host{};
    array<char, NI_MAXSERV> service{};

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

#endif // __linux__ || __APPLE__
