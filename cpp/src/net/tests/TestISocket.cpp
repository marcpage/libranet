#include <gtest/gtest.h>
#include <algorithm>
#include <cstddef>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "net/Address.hpp"
#include "net/ISocket.hpp"

using net::Address;
using net::ISocket;
using std::byte;
using std::logic_error;
using std::min;
using std::runtime_error;
using std::size_t;
using std::string;
using std::string_view;
using std::vector;
using std::chrono_literals::operator""ms;

namespace {

// A socket that keeps what is sent to it, at most a set number of bytes at a
// time, and the timeouts it is given. It cannot listen, accept, receive, or
// say its addresses.
class ScriptedSocket : public ISocket {
public:
    explicit ScriptedSocket(size_t send_limit);

    [[nodiscard]] const string& sent() const noexcept;
    [[nodiscard]] Milliseconds receive_timeout() const noexcept;
    [[nodiscard]] Milliseconds send_timeout() const noexcept;

    void listen(int backlog) override;
    [[nodiscard]] Ptr accept() override;
    size_t send(string_view data) override;
    bool receive(vector<byte>& buffer) override;
    [[nodiscard]] Address local_address() const override;
    [[nodiscard]] Address remote_address() const override;
    [[nodiscard]] bool is_open() const noexcept override;
    void set_receive_timeout(Milliseconds timeout) override;
    void set_send_timeout(Milliseconds timeout) override;
    void shutdown() override;
    void close() override;

private:
    size_t m_send_limit;
    string m_sent;
    Milliseconds m_receive_timeout{};
    Milliseconds m_send_timeout{};
};

ScriptedSocket::ScriptedSocket(size_t send_limit)
    : m_send_limit(send_limit) {}

const string& ScriptedSocket::sent() const noexcept {
    return m_sent;
}

ISocket::Milliseconds ScriptedSocket::receive_timeout() const noexcept {
    return m_receive_timeout;
}

ISocket::Milliseconds ScriptedSocket::send_timeout() const noexcept {
    return m_send_timeout;
}

void ScriptedSocket::listen([[maybe_unused]] int backlog) {
    throw logic_error("ScriptedSocket cannot listen");
}

ISocket::Ptr ScriptedSocket::accept() {
    throw logic_error("ScriptedSocket cannot accept");
}

size_t ScriptedSocket::send(string_view data) {
    const auto count = min(data.size(), m_send_limit);

    m_sent.append(data.substr(0, count));
    return count;
}

bool ScriptedSocket::receive([[maybe_unused]] vector<byte>& buffer) {
    throw logic_error("ScriptedSocket cannot receive");
}

Address ScriptedSocket::local_address() const {
    throw logic_error("ScriptedSocket has no address");
}

Address ScriptedSocket::remote_address() const {
    throw logic_error("ScriptedSocket has no address");
}

bool ScriptedSocket::is_open() const noexcept {
    return true;
}

void ScriptedSocket::set_receive_timeout(Milliseconds timeout) {
    m_receive_timeout = timeout;
}

void ScriptedSocket::set_send_timeout(Milliseconds timeout) {
    m_send_timeout = timeout;
}

void ScriptedSocket::shutdown() {}

void ScriptedSocket::close() {}

} // namespace

TEST(ISocketTest, SendAllSendsInPieces) {
    constexpr size_t send_limit = 3;
    ScriptedSocket socket(send_limit);

    socket.send_all("hello world");

    EXPECT_EQ(socket.sent(), "hello world");
}

TEST(ISocketTest, SendAllRefusesWhenNothingIsSent) {
    ScriptedSocket socket(0);

    EXPECT_THROW(socket.send_all("hello"), runtime_error);
}

TEST(ISocketTest, SetTimeoutSetsBoth) {
    constexpr auto timeout = 250ms;
    ScriptedSocket socket(0);

    socket.set_timeout(timeout);

    EXPECT_EQ(socket.receive_timeout(), timeout);
    EXPECT_EQ(socket.send_timeout(), timeout);
}

TEST(ISocketTest, BindAndConnectMakeThePlatformsSockets) {
    const auto server = ISocket::bind(Address("127.0.0.1", 0));
    ASSERT_NE(server, nullptr);
    server->listen(1);

    const auto client = ISocket::connect(server->local_address());
    ASSERT_NE(client, nullptr);

    EXPECT_TRUE(client->is_open());
}
