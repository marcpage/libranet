#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace net {

// An IP address, with an IPv4 address held as the IPv4-mapped IPv6 address of
// it (RFC 4291 §2.5.5.2), so that ::ffff:203.0.113.42 is 203.0.113.42.
class IpAddress {
public:
    // As inet_pton() reads one, without brackets or a zone. Nothing when text
    // names none, as a host name does.
    [[nodiscard]] static std::optional<IpAddress> try_parse(std::string_view text);

    // In 127.0.0.0/8 (RFC 1122 §3.2.1.3), or ::1 (RFC 4291 §2.5.3).
    [[nodiscard]] bool is_loopback() const;
    // An IPv4 address itself, and an IPv6 one's /64, with the rest zero: a
    // client on an IPv6 network may choose any address in its /64 (RFC 4291
    // §2.5.4).
    [[nodiscard]] IpAddress network() const;
    // As inet_ntop() writes it (RFC 5952).
    [[nodiscard]] std::string to_string() const;
    // As a URL names it as its host: IPv6 in brackets (RFC 3986 §3.2.2).
    [[nodiscard]] std::string url_host() const;

    friend bool operator==(const IpAddress& left, const IpAddress& right) noexcept;
    friend bool operator!=(const IpAddress& left, const IpAddress& right) noexcept;

private:
    // RFC 4291 §2.
    static constexpr std::size_t ipv6_size = 16;

    using Bytes = std::array<std::uint8_t, ipv6_size>;

    // ::ffff:0:0/96: an IPv4-mapped address's first 12 bytes.
    static constexpr Bytes mapped_prefix{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF, 0, 0, 0, 0};
    static constexpr std::ptrdiff_t mapped_prefix_size = 12;
    static constexpr std::ptrdiff_t ipv6_network_size = 8;
    static constexpr Bytes ipv6_loopback{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};
    static constexpr std::uint8_t ipv4_loopback = 127;

    Bytes m_bytes;

    explicit IpAddress(const Bytes& bytes);

    [[nodiscard]] bool _is_ipv4() const;
};

} // namespace net
