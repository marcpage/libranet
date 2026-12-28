#include <gtest/gtest.h>
#include <cstddef>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "io/IReader.hpp"
#include "net/Address.hpp"
#include "storage/Identifier.hpp"
#include "web/ConnectionInfo.hpp"

using io::IReader;
using net::Address;
using std::byte;
using std::invalid_argument;
using std::make_unique;
using std::nullopt;
using std::optional;
using std::size_t;
using std::string;
using std::string_view;
using storage::Identifier;
using web::ConnectionInfo;

namespace {

// Where a connection came from: an address set aside for documentation
// (RFC 5737), and a port the system might pick for a client.
constexpr string_view remote_host = "192.0.2.1";
constexpr Address::Port remote_port = 50'000;

// The address of this machine the connection reached: another set aside for
// documentation, and the port a node might listen on.
constexpr string_view local_host = "198.51.100.1";
constexpr Address::Port local_port = 8'080;

// The ids of two nodes, each the identifier of its public key (HttpApi
// §11.2): here the SHA-256 of nothing, and of "abc" (FIPS 180-2 B.1).
constexpr string_view first_node =
    "sha256/e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855";
constexpr string_view second_node =
    "sha256/ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";

// A connection from remote_host and remote_port, to local_host and
// local_port.
ConnectionInfo from_remote() {
    return {Address(remote_host, remote_port), Address(local_host, local_port)};
}

// Whether a connection from source, to reached, has a client on this machine.
bool is_local(string_view source, string_view reached = local_host) {
    return ConnectionInfo(Address(source, remote_port), Address(reached, local_port))
        .has_local_client();
}

// The id of the node the connection knows, or "" when it knows none.
string node_of(const ConnectionInfo& connection) {
    const auto& node = connection.node();

    return node.has_value() ? node->to_string() : "";
}

// A reader of nothing.
class EmptyReader final : public IReader {
public:
    [[nodiscard]] optional<size_t> read_some(byte* /*data*/,
                                             size_t /*size*/) override {
        return nullopt;
    }
};

} // namespace

TEST(ConnectionInfoTest, KeepsTheAddressItCameFrom) {
    const auto connection = from_remote();

    EXPECT_EQ(connection.remote_address().host(), remote_host);
    EXPECT_EQ(connection.remote_address().port(), remote_port);
}

TEST(ConnectionInfoTest, KeepsTheAddressItReached) {
    const auto connection = from_remote();

    EXPECT_EQ(connection.local_address().host(), local_host);
    EXPECT_EQ(connection.local_address().port(), local_port);
}

// 127.0.0.0/8 and ::1, an IPv4 one in its IPv4-mapped form too (HttpApi
// §2.3).
TEST(ConnectionInfoTest, ALoopbackClientIsLocal) {
    for (const auto* const source :
         {"127.0.0.1", "127.1.2.3", "::1", "::ffff:127.0.0.1", "::ffff:7f00:1"}) {
        EXPECT_TRUE(is_local(source)) << source;
    }
}

// A client on this machine that connects to one of its network addresses
// comes from that address (HttpApi §2.3).
TEST(ConnectionInfoTest, AClientFromTheAddressItReachedIsLocal) {
    constexpr auto ipv4 = "198.51.100.1";
    constexpr auto mapped = "::ffff:198.51.100.1";

    EXPECT_TRUE(is_local(ipv4, ipv4));
    EXPECT_TRUE(is_local(mapped, mapped));
    EXPECT_TRUE(is_local(mapped, ipv4));
    EXPECT_TRUE(is_local(ipv4, mapped));
    EXPECT_TRUE(is_local("2001:db8::1", "2001:DB8:0::1"));
}

TEST(ConnectionInfoTest, AClientElsewhereIsNotLocal) {
    for (const auto* const source :
         {"192.0.2.1", "198.51.100.2", "::ffff:192.0.2.1", "2001:db8::1"}) {
        EXPECT_FALSE(is_local(source)) << source;
    }

    // Reaching a loopback address does not make a client local, nor does
    // reaching one that cannot be read.
    EXPECT_FALSE(is_local(remote_host, "127.0.0.1"));
    EXPECT_FALSE(is_local(remote_host, ""));
}

// A name does not say which address it is, even when both ends give it.
TEST(ConnectionInfoTest, AClientFromNoIpAddressIsNotLocal) {
    for (const auto* const source : {"", "localhost", "127.0.0.1:8080"}) {
        EXPECT_FALSE(is_local(source, source)) << source;
    }
}

TEST(ConnectionInfoTest, CountsEachRequest) {
    auto connection = from_remote();

    EXPECT_EQ(connection.request_count(), 0U);

    connection.count_request();
    EXPECT_EQ(connection.request_count(), 1U);

    connection.count_request();
    connection.count_request();
    EXPECT_EQ(connection.request_count(), 3U);
}

TEST(ConnectionInfoTest, KnowsNoNodeUntilOneIsSet) {
    const auto connection = from_remote();

    EXPECT_FALSE(connection.node().has_value());
}

// The node set last is the one known, as a later request may be signed by
// another.
TEST(ConnectionInfoTest, KnowsTheNodeSetLast) {
    auto connection = from_remote();

    connection.set_node(Identifier::parse(first_node));
    EXPECT_EQ(node_of(connection), first_node);

    connection.set_node(Identifier::parse(second_node));
    EXPECT_EQ(node_of(connection), second_node);
}

TEST(ConnectionInfoTest, StaysOpenUntilClosedAfterTheAnswer) {
    auto connection = from_remote();

    EXPECT_FALSE(connection.is_closing());

    connection.close_after_answer();
    EXPECT_TRUE(connection.is_closing());
}

// The body given last is the one sent, and is held only until it is taken.
TEST(ConnectionInfoTest, HoldsABodyUntilItIsTaken) {
    constexpr size_t length = 5;
    auto connection = from_remote();
    auto reader = make_unique<EmptyReader>();
    const auto* const given = reader.get();

    EXPECT_FALSE(connection.take_body().has_value());

    connection.send_body(make_unique<EmptyReader>(), 1);
    connection.send_body(std::move(reader), length);

    const auto body = connection.take_body();

    ASSERT_TRUE(body.has_value());
    // The check does not follow ASSERT_TRUE.
    // NOLINTBEGIN(bugprone-unchecked-optional-access)
    EXPECT_EQ(body->reader.get(), given);
    EXPECT_EQ(body->length, length);
    // NOLINTEND(bugprone-unchecked-optional-access)
    EXPECT_FALSE(connection.take_body().has_value());
}

TEST(ConnectionInfoTest, BodyWithoutAReaderIsRefused) {
    auto connection = from_remote();

    EXPECT_THROW(connection.send_body(nullptr, 1), invalid_argument);
    EXPECT_FALSE(connection.take_body().has_value());
}

TEST(ConnectionInfoTest, SenderIsTheNodeOnceKnown) {
    auto connection = from_remote();

    EXPECT_EQ(connection.sender(), "192.0.2.1:50000");

    connection.set_node(Identifier::parse(first_node));
    EXPECT_EQ(connection.sender(), first_node);
}
