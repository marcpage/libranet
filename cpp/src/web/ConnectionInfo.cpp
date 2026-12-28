#include "ConnectionInfo.hpp"

#include <cstddef>
#include <optional>
#include <string>
#include <utility>

#include "io/IReader.hpp"
#include "net/Address.hpp"
#include "net/IpAddress.hpp"
#include "storage/Identifier.hpp"
#include "types/Check.hpp"

using io::IReader;
using net::Address;
using net::IpAddress;
using std::exchange;
using std::nullopt;
using std::optional;
using std::size_t;
using std::string;
using storage::Identifier;
using types::Check;

namespace web {

ConnectionInfo::ConnectionInfo(Address remote_address, Address local_address)
    : m_remote_address(std::move(remote_address)), m_local_address(std::move(local_address)) {}

const Address& ConnectionInfo::remote_address() const noexcept {
    return m_remote_address;
}

const Address& ConnectionInfo::local_address() const noexcept {
    return m_local_address;
}

// A client elsewhere cannot come from the address it reached, since the
// replies to it never leave this machine. An IPv4-mapped address is the IPv4
// address it maps, and one that is no IP address is no client's here.
bool ConnectionInfo::has_local_client() const {
    const auto source = IpAddress::try_parse(m_remote_address.host());

    if (!source) {
        return false;
    }

    return source->is_loopback() || source == IpAddress::try_parse(m_local_address.host());
}

size_t ConnectionInfo::request_count() const noexcept {
    return m_request_count;
}

void ConnectionInfo::count_request() noexcept {
    ++m_request_count;
}

const optional<Identifier>& ConnectionInfo::node() const noexcept {
    return m_node;
}

void ConnectionInfo::set_node(Identifier new_node) {
    m_node = std::move(new_node);
}

string ConnectionInfo::sender() const {
    return m_node ? m_node->to_string() : m_remote_address.to_string();
}

bool ConnectionInfo::is_closing() const noexcept {
    return m_closing;
}

void ConnectionInfo::close_after_answer() noexcept {
    m_closing = true;
}

void ConnectionInfo::send_body(IReader::Ptr reader, size_t length) {
    reader = Check::present(std::move(reader), "The reader of a body read as it is sent");
    m_body = Body{std::move(reader), length};
}

optional<ConnectionInfo::Body> ConnectionInfo::take_body() noexcept {
    return exchange(m_body, nullopt);
}

} // namespace web
