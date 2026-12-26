#include "ISocket.hpp"

#include <cstddef>
#include <stdexcept>
#include <string_view>

#include "Address.hpp"

#if defined(__linux__) || defined(__APPLE__)
#include "SocketPosix.hpp"
using Socket = net::SocketPosix;
#else
#error "Unsupported Platform"
#endif

using std::runtime_error;
using std::size_t;
using std::string_view;

namespace net {

ISocket::Ptr ISocket::bind(const Address& address) {
    return Socket::bind(address);
}

ISocket::Ptr ISocket::connect(const Address& address, Milliseconds timeout) {
    return Socket::connect(address, timeout);
}

void ISocket::send_all(string_view data) {
    size_t total_sent = 0;

    while (total_sent < data.size()) {
        const auto remaining = data.substr(total_sent);
        const auto sent = send(remaining);

        if (0 == sent) {
            throw runtime_error("Connection closed unexpectedly during send_all");
        }

        total_sent += sent;
    }
}

void ISocket::set_timeout(Milliseconds timeout) {
    set_receive_timeout(timeout);
    set_send_timeout(timeout);
}

} // namespace net
