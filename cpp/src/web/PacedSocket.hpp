#pragma once

#include <chrono>
#include <cstddef>
#include <functional>
#include <optional>
#include <string_view>

#include "io/IReader.hpp"
#include "io/SocketReader.hpp"
#include "net/ISocket.hpp"

namespace web {

// A client's connection, which throws std::system_error once the client has
// been too slow to send a request or take its answer. Only the time spent
// waiting on the client counts. It does not own the socket, which must
// outlive it.
class PacedSocket final : public io::IReader {
public:
    using Milliseconds = std::chrono::milliseconds;

    struct Limits {
        Milliseconds idle_timeout_ms{}; // Without a byte; zero for no limit
        Milliseconds head_timeout_ms{};
        std::size_t min_bytes_per_second{0}; // Of a body or an answer, on average
        Milliseconds slow_grace_ms{};        // Besides what min_bytes_per_second allows
    };

    PacedSocket(net::ISocket& socket, const Limits& limits);

    // Each says what is read or sent next. A request may be waited for as long
    // as the idle limit; its head's time starts with its first byte, when
    // on_first_byte is called.
    void await_request(std::function<void()> on_first_byte);
    void start_head();
    void start_body();
    void start_answer();

    [[nodiscard]] std::optional<std::size_t> read_some(std::byte* data, std::size_t size) override;
    void send_all(std::string_view data);

private:
    using Clock = std::chrono::steady_clock;

    // Mistaken: the constructor initializes both.
    // cppcheck-suppress uninitMemberVarPrivate
    net::ISocket* m_socket;
    // cppcheck-suppress uninitMemberVarPrivate
    io::SocketReader m_reader;
    Limits m_limits;
    std::function<void()> m_on_first_byte; // Empty but while a request is awaited
    Clock::duration m_time_left{};         // Before the client is too slow
    std::size_t m_bytes_per_second{0};     // Which add to m_time_left; zero for none

    void _start(Milliseconds time, std::size_t bytes_per_second);
    [[nodiscard]] Milliseconds _next_timeout_ms() const;
    void _update_time_left(std::size_t bytes, Clock::time_point started);
};

} // namespace web
