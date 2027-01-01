#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace net {

// cppcheck-suppress noConstructor
class Address {
public:
    using Port = std::uint16_t;

    // This machine's own, and every address it has, IPv6 and IPv4.
    static constexpr auto ipv4_loopback = "127.0.0.1";
    static constexpr auto ipv6_loopback = "::1";
    static constexpr auto every_address = "::";
    // The name of this machine's own.
    static constexpr auto localhost = "localhost";

    [[nodiscard]] static Address parse(std::string_view endpoint);

    Address(std::string_view host, Port port);

    [[nodiscard]] const std::string& host() const noexcept;
    [[nodiscard]] Port port() const noexcept;
    [[nodiscard]] std::string to_string() const;
    [[nodiscard]] std::vector<std::string> resolve() const;
    [[nodiscard]] static std::vector<std::string> local_addresses();

private:
    std::string m_host;
    // Mistaken: cppcheck loses the constructors in files `using` the class.
    // cppcheck-suppress uninitMemberVarNoCtor
    Port m_port;
};

} // namespace net
