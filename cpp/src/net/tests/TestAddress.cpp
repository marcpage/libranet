#include <gtest/gtest.h>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "net/Address.hpp"
#include "net/IpAddress.hpp"

using net::Address;
using net::IpAddress;
using std::invalid_argument;
using std::runtime_error;
using std::string;
using std::string_view;
using std::vector;

namespace {

// Ports the tests make addresses with.
constexpr auto ssh_port = 22;
constexpr auto http_port = 80;
constexpr auto development_port = 3'000;
constexpr auto alternate_http_port = 8'080;
constexpr auto highest_port = 65'535;

// What Address::parse() says of endpoint as it turns it down, or nothing
// when it does not.
string refusal_of(string_view endpoint) {
    try {
        (void)Address::parse(endpoint);
    } catch (const invalid_argument& error) {
        return error.what();
    }

    return {};
}

} // namespace

TEST(AddressTest, ConstructorsAndGetters) {
    // Standard constructor with IPv4 host and standard HTTP port
    const Address first("127.0.0.1", http_port);
    EXPECT_EQ(first.host(), "127.0.0.1");
    EXPECT_EQ(first.port(), http_port);

    // Standard constructor with hostname and high port boundary
    const Address second("localhost", highest_port);
    EXPECT_EQ(second.host(), "localhost");
    EXPECT_EQ(second.port(), highest_port);

    // Constructor with IPv6 host
    const Address third("::1", alternate_http_port);
    EXPECT_EQ(third.host(), "::1");
    EXPECT_EQ(third.port(), alternate_http_port);
}

TEST(AddressTest, ParsingIpv4AndHostnames) {
    const Address first = Address::parse("192.168.1.1:8080");
    EXPECT_EQ(first.host(), "192.168.1.1");
    EXPECT_EQ(first.port(), 8'080);

    const Address second = Address::parse("example.com:443");
    EXPECT_EQ(second.host(), "example.com");
    EXPECT_EQ(second.port(), 443);

    const Address third = Address::parse("0.0.0.0:0");
    EXPECT_EQ(third.host(), "0.0.0.0");
    EXPECT_EQ(third.port(), 0);
}

TEST(AddressTest, ParsingIpv6) {
    // Bracketed IPv6 address
    const Address first = Address::parse("[::1]:80");
    EXPECT_EQ(first.host(), "::1");
    EXPECT_EQ(first.port(), 80);

    // Full IPv6 address with brackets
    const Address second = Address::parse("[2001:db8::1]:8080");
    EXPECT_EQ(second.host(), "2001:db8::1");
    EXPECT_EQ(second.port(), 8'080);
}

TEST(AddressTest, FormattingToString) {
    // Standard IPv4 to_string
    const Address first("127.0.0.1", alternate_http_port);
    EXPECT_EQ(first.to_string(), "127.0.0.1:8080");

    // Hostname to_string
    const Address second("localhost", development_port);
    EXPECT_EQ(second.to_string(), "localhost:3000");

    // IPv6 auto-wrapping brackets check
    const Address third("::1", http_port);
    EXPECT_EQ(third.to_string(), "[::1]:80");

    const Address fourth("fe80::1ff:fe23:4567:890a", ssh_port);
    EXPECT_EQ(fourth.to_string(), "[fe80::1ff:fe23:4567:890a]:22");
}

TEST(AddressTest, ParsingExceptions) {
    // Missing colon / port delimiter
    EXPECT_THROW((void)Address::parse("127.0.0.1"), invalid_argument);

    // Invalid non-numeric port
    EXPECT_EQ(refusal_of("127.0.0.1:abc"), "Invalid address format, port is not a number");
    EXPECT_EQ(refusal_of("127.0.0.1:80abc"), "Invalid address format, port is not a number");
    EXPECT_EQ(refusal_of("127.0.0.1:+80"), "Invalid address format, port is not a number");
    EXPECT_EQ(refusal_of("127.0.0.1:"), "Invalid address format, port is not a number");

    // Empty string
    EXPECT_THROW((void)Address::parse(""), invalid_argument);
}

TEST(AddressTest, PortOutOfRange) {
    // Too large for a port, too large for an int, and negative: none wrap
    // around to some other port.
    EXPECT_THROW((void)Address::parse("127.0.0.1:65536"), invalid_argument);
    EXPECT_THROW((void)Address::parse("127.0.0.1:99999999999"), invalid_argument);
    EXPECT_THROW((void)Address::parse("127.0.0.1:-1"), invalid_argument);
    EXPECT_EQ(Address::parse("127.0.0.1:65535").port(), 65'535);
}

TEST(AddressTest, BracketsOnlyAroundIpv6) {
    EXPECT_THROW((void)Address::parse("[[]]:4"), invalid_argument);
    EXPECT_THROW((void)Address::parse("[::1:80"), invalid_argument);
    EXPECT_THROW((void)Address::parse("exa]mple.com:80"), invalid_argument);
    EXPECT_EQ(Address::parse("[::1]:80").host(), "::1");
}

TEST(AddressTest, Resolve) {
    // 1. Resolve loopback address
    const Address first("127.0.0.1", http_port);
    const vector<string> resolved_ips = first.resolve();

    // Should resolve to at least one entry (e.g., "127.0.0.1" or loopback
    // representation)
    EXPECT_FALSE(resolved_ips.empty());

    // 2. Resolve localhost hostname
    const Address second("localhost", http_port);
    const vector<string> resolved_local = second.resolve();
    EXPECT_FALSE(resolved_local.empty());

    // 3. Test that resolving a non-existent or invalid host throws a
    // runtime_error
    const Address third("this-host-definitely-does-not-exist-12345.invalid", http_port);
    EXPECT_THROW((void)third.resolve(), runtime_error);
}

TEST(AddressTest, ResolveGivesTheNumericAddressFirst) {
    const auto ipv4 = Address("127.0.0.1", http_port).resolve();
    const auto ipv6 = Address("::1", http_port).resolve();

    ASSERT_FALSE(ipv4.empty());
    ASSERT_FALSE(ipv6.empty());
    EXPECT_EQ(ipv4.front(), "127.0.0.1");
    EXPECT_EQ(ipv6.front(), "::1");
}

// Each is an address alone, without the interface an IPv6 one is scoped to.
TEST(AddressTest, LocalAddressesAreNumericWithoutAScope) {
    for (const auto& address : Address::local_addresses()) {
        EXPECT_TRUE(IpAddress::try_parse(address)) << address;
    }
}

TEST(AddressTest, LocalAddresses) {
    const vector<string> addresses = Address::local_addresses();

    // A machine should at least have loopback addresses (like 127.0.0.1 or
    // ::1) active
    EXPECT_FALSE(addresses.empty());
}
