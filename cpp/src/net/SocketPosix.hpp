#pragma once

#if defined(__linux__) || defined(__APPLE__)

#include <cstddef>
#include <string_view>
#include <vector>

#include "Address.hpp"
#include "ISocket.hpp"

namespace net {

class SocketPosix final : public ISocket {
public:
    // cppcheck-suppress duplInheritedMember
    [[nodiscard]] static ISocket::Ptr bind(const Address& address);
    // cppcheck-suppress duplInheritedMember
    [[nodiscard]] static ISocket::Ptr connect(const Address& address,
                                              Milliseconds timeout_ms = Milliseconds::zero());

    ~SocketPosix() override;

    void listen(int backlog) override;
    [[nodiscard]] Ptr accept() override;
    std::size_t send(std::string_view data) override;
    bool receive(std::vector<std::byte>& buffer) override;
    [[nodiscard]] Address local_address() const override;
    [[nodiscard]] Address remote_address() const override;
    [[nodiscard]] bool is_open() const noexcept override;
    void set_receive_timeout(Milliseconds new_timeout_ms) override;
    void set_send_timeout(Milliseconds new_timeout_ms) override;
    void shutdown() override;
    void close() override;

    SocketPosix(const SocketPosix&) = delete;
    SocketPosix& operator=(const SocketPosix&) = delete;
    SocketPosix(SocketPosix&&) = delete;
    SocketPosix& operator=(SocketPosix&&) = delete;

private:
    int m_socket_fd;

    explicit SocketPosix(int socket_fd) noexcept;
};

} // namespace net

#endif // __linux__ || __APPLE__
