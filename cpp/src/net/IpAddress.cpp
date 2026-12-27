#include "IpAddress.hpp"

#include <algorithm>
#include <array>
#include <iterator>
#include <string>

using std::equal;
using std::next;
using std::string;

namespace net {

IpAddress::IpAddress(const Bytes& bytes)
    : m_bytes(bytes) {}

bool IpAddress::is_loopback() const {
    if (_is_ipv4()) {
        return ipv4_loopback == *next(m_bytes.begin(), mapped_prefix_size);
    }

    return ipv6_loopback == m_bytes;
}

string IpAddress::url_host() const {
    if (_is_ipv4()) {
        return to_string();
    }

    return "[" + to_string() + "]";
}

bool operator==(const IpAddress& left, const IpAddress& right) noexcept {
    return left.m_bytes == right.m_bytes;
}

bool operator!=(const IpAddress& left, const IpAddress& right) noexcept {
    return !(left == right);
}

bool IpAddress::_is_ipv4() const {
    return equal(mapped_prefix.begin(), next(mapped_prefix.begin(), mapped_prefix_size),
                 m_bytes.begin());
}

} // namespace net
