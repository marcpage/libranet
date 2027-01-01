#include "Address.hpp"

#include <stdexcept>
#include <string>
#include <string_view>

#include "logger/Logger.hpp"
#include "types/Converter.hpp"

using std::invalid_argument;
using std::out_of_range;
using std::string;
using std::string_view;
using types::Converter;

namespace net {

Address Address::parse(string_view endpoint) {
    // Look for the last colon to separate host and port (handles IPv6 vs IPv4)
    const auto position = endpoint.rfind(':');

    if (string_view::npos == position) {
        throw invalid_argument("Invalid address format, missing port");
    }

    string_view host = endpoint.substr(0, position);
    const string_view port_text = endpoint.substr(position + 1);

    // Strip brackets if it's an IPv6 address like [::1]:80
    if (!host.empty() && '[' == host.front() && ']' == host.back()) {
        host = host.substr(1, host.size() - 2);
    }

    // Only the brackets around an IPv6 address: in a host they would be
    // written as if they were those.
    if (host.find_first_of("[]") != string_view::npos) {
        throw invalid_argument("Invalid address format, brackets in the host");
    }

    try {
        return {host, Converter::parse_decimal<Port>(port_text)};
    } catch (const invalid_argument& error) {
        lDebug << "Could not read an address's port:" << error.what();
        throw invalid_argument("Invalid address format, port is not a number");
    } catch (const out_of_range& error) {
        lDebug << "Could not read an address's port:" << error.what();
        throw invalid_argument("Invalid address format, port out of range");
    }
}

Address::Address(string_view host, Port port)
    : m_host(host), m_port(port) {}

const string& Address::host() const noexcept {
    return m_host;
}

Address::Port Address::port() const noexcept {
    return m_port;
}

string Address::to_string() const {
    // Basic formatting handling IPv6 vs IPv4 layout if needed
    if (m_host.find(':') != string::npos) {
        return "[" + m_host + "]:" + std::to_string(m_port);
    }

    return m_host + ":" + std::to_string(m_port);
}

} // namespace net
