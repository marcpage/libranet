#pragma once

#include <chrono>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <vector>

#include "net/Address.hpp"
#include "net/ISocket.hpp"
#include "net/IpAddress.hpp"
#include "types/Converter.hpp"

// What the tests of more than one library use to talk to a server they run.
namespace fixtures {

// A connection to address, once the server there is listening. A server
// binds when it is made, but listens only once its thread has started. Until
// then, Linux refuses a connection to it, and macOS holds one until it
// listens. A server that sends nothing fails the test that reads from it,
// rather than have it wait forever.
inline net::ISocket::Ptr connect_when_listening(const net::Address& address) {
    constexpr auto listen_timeout = std::chrono::seconds(30);
    constexpr auto retry_interval = std::chrono::milliseconds(5);
    constexpr auto answer_timeout = std::chrono::seconds(30);
    const auto deadline = std::chrono::steady_clock::now() + listen_timeout;

    while (true) {
        try {
            auto connection = net::ISocket::connect(address);

            connection->set_receive_timeout(answer_timeout);
            return connection;
        } catch (const std::system_error&) {
            if (std::chrono::steady_clock::now() >= deadline) {
                throw;
            }
        }

        std::this_thread::sleep_for(retry_interval);
    }
}

// An IPv4 address of this machine that is not loopback, where a client on this
// machine that connects to it comes from too. Nothing where it has none, as
// with no network.
inline std::optional<std::string> own_address() {
    for (const auto& text : net::Address::local_addresses()) {
        const auto address = net::IpAddress::try_parse(text);

        if (address && !address->is_loopback() && std::string::npos == text.find(':')) {
            return text;
        }
    }

    return std::nullopt;
}

// What the server at address answers to request, sent on a connection of its
// own, until it closes the connection.
inline std::string answer_to(const net::Address& address, std::string_view request) {
    constexpr std::size_t read_size = 4'096;
    const auto connection = connect_when_listening(address);
    std::string answer;
    std::vector<std::byte> buffer(read_size);

    connection->send_all(request);

    while (connection->receive(buffer)) {
        answer += types::Converter::text_of(buffer);
        buffer.resize(read_size);
    }

    return answer;
}

} // namespace fixtures
