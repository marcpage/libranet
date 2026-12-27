#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <utility>

#include "io/IReader.hpp"
#include "net/Address.hpp"
#include "net/IpAddress.hpp"
#include "storage/Identifier.hpp"
#include "types/Check.hpp"

namespace web {

// What a handler knows of the connection a request came on, used only by the
// thread serving it.
class ConnectionInfo {
public:
    // A body the server reads as it sends it.
    struct Body {
        io::IReader::Ptr reader; // Never null
        std::size_t length{0};
    };

    ConnectionInfo(net::Address remote_address, net::Address local_address);

    [[nodiscard]] const net::Address& remote_address() const noexcept;
    // The address of this machine the connection reached (HttpApi §2.3,
    // §2.4).
    [[nodiscard]] const net::Address& local_address() const noexcept;
    // Whether the client is on this machine: it came from a loopback address,
    // or from the address it reached (HttpApi §2.4).
    [[nodiscard]] bool has_local_client() const;

    // The one being answered included.
    [[nodiscard]] std::size_t requests() const noexcept;
    void add_a_request() noexcept;

    // Once verified (HttpApi §11), and nothing before.
    [[nodiscard]] const std::optional<storage::Identifier>& node() const noexcept;
    void set_node(storage::Identifier new_node);
    // The node(), or, when there is none, the address the connection came
    // from.
    [[nodiscard]] std::string sender() const;

    [[nodiscard]] bool is_closing() const noexcept;
    // Once the answer being made is sent, saying so in its Connection header.
    void close_after_answer() noexcept;

    // Has the server send length bytes of reader as the body of the answer
    // being made, whose Response is left without one. It reads them after the
    // handler returns, so reader must own, or share, what it reads from.
    // Throws std::invalid_argument for no reader.
    void send_body(io::IReader::Ptr reader, std::size_t length);
    // The body to send, which is then no longer held.
    [[nodiscard]] std::optional<Body> take_body() noexcept;

private:
    // Mistaken: cppcheck loses the constructor in files `using` the class.
    // cppcheck-suppress-begin uninitMemberVarPrivate
    net::Address m_remote_address;
    net::Address m_local_address;
    // cppcheck-suppress-end uninitMemberVarPrivate
    std::size_t m_requests = 0;
    std::optional<storage::Identifier> m_node;
    bool m_closing = false;
    std::optional<Body> m_body; // Of the answer being made
};

inline ConnectionInfo::ConnectionInfo(net::Address remote_address, net::Address local_address)
    : m_remote_address(std::move(remote_address)), m_local_address(std::move(local_address)) {}

inline const net::Address& ConnectionInfo::remote_address() const noexcept {
    return m_remote_address;
}

inline const net::Address& ConnectionInfo::local_address() const noexcept {
    return m_local_address;
}

// A client elsewhere cannot come from the address it reached, since the
// replies to it never leave this machine. An IPv4-mapped address is the IPv4
// address it maps, and one that is no IP address is no client's here.
inline bool ConnectionInfo::has_local_client() const {
    const auto source = net::IpAddress::parse(m_remote_address.host());

    if (!source) {
        return false;
    }

    return source->is_loopback() || source == net::IpAddress::parse(m_local_address.host());
}

inline std::size_t ConnectionInfo::requests() const noexcept {
    return m_requests;
}

inline void ConnectionInfo::add_a_request() noexcept {
    ++m_requests;
}

inline const std::optional<storage::Identifier>& ConnectionInfo::node() const noexcept {
    return m_node;
}

inline void ConnectionInfo::set_node(storage::Identifier new_node) {
    m_node = std::move(new_node);
}

inline std::string ConnectionInfo::sender() const {
    return m_node ? m_node->to_string() : m_remote_address.to_string();
}

inline bool ConnectionInfo::is_closing() const noexcept {
    return m_closing;
}

inline void ConnectionInfo::close_after_answer() noexcept {
    m_closing = true;
}

inline void ConnectionInfo::send_body(io::IReader::Ptr reader, std::size_t length) {
    reader = types::Check::present(std::move(reader), "The reader of a body read as it is sent");
    m_body = Body{std::move(reader), length};
}

inline std::optional<ConnectionInfo::Body> ConnectionInfo::take_body() noexcept {
    return std::exchange(m_body, std::nullopt);
}

} // namespace web
