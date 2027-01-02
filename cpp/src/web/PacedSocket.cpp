#include "PacedSocket.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <functional>
#include <optional>
#include <string_view>
#include <system_error>
#include <utility>

#include "net/ISocket.hpp"
#include "types/Constants.hpp"

using net::ISocket;
using std::byte;
using std::errc;
using std::function;
using std::make_error_code;
using std::min;
using std::optional;
using std::size_t;
using std::string_view;
using std::system_error;
using std::chrono::duration;
using std::chrono::duration_cast;
using types::read_chunk_size;
using web::PacedSocket;

namespace web {

PacedSocket::PacedSocket(ISocket& socket, const Limits& limits)
    : m_socket(&socket)
    , m_reader(socket)
    , m_limits(limits) {}

void PacedSocket::await_request(function<void()> on_first_byte) {
    m_on_first_byte = std::move(on_first_byte);
}

void PacedSocket::start_head() {
    _start(m_limits.head_timeout_ms, 0);
}

void PacedSocket::start_body() {
    _start(m_limits.slow_grace_ms, m_limits.min_bytes_per_second);
}

void PacedSocket::start_answer() {
    _start(m_limits.slow_grace_ms, m_limits.min_bytes_per_second);
}

optional<size_t> PacedSocket::read_some(byte* data, size_t size) {
    if (m_on_first_byte) {
        m_socket->set_receive_timeout(m_limits.idle_timeout_ms);

        const auto read = m_reader.read_some(data, size);

        if (read) {
            std::exchange(m_on_first_byte, nullptr)();
            start_head();
        }

        return read;
    }

    m_socket->set_receive_timeout(_next_timeout_ms());

    const auto started = Clock::now();
    const auto read = m_reader.read_some(data, size);

    _update_time_left(read.value_or(0), started);
    return read;
}

// Sends a piece at a time, as a send that takes long may go on past its
// timeout while the client takes a little at a time.
void PacedSocket::send_all(string_view data) {
    while (!data.empty()) {
        m_socket->set_send_timeout(_next_timeout_ms());

        const auto started = Clock::now();
        const auto sent = m_socket->send(data.substr(0, read_chunk_size));

        _update_time_left(sent, started);
        data.remove_prefix(sent);
    }
}

void PacedSocket::_start(Milliseconds time, size_t bytes_per_second) {
    m_time_left = time;
    m_bytes_per_second = bytes_per_second;
}

// How long the next read or send may take. Throws system_error where the
// client has no time left.
PacedSocket::Milliseconds PacedSocket::_next_timeout_ms() const {
    if (m_time_left <= Clock::duration::zero()) {
        throw system_error(make_error_code(errc::timed_out), "The client is too slow");
    }

    const auto left_ms = std::chrono::ceil<Milliseconds>(m_time_left);

    if (Milliseconds::zero() == m_limits.idle_timeout_ms) {
        return left_ms;
    }

    return min(left_ms, m_limits.idle_timeout_ms);
}

// Takes the time since started from what is left, and adds what bytes earn.
void PacedSocket::_update_time_left(size_t bytes, Clock::time_point started) {
    m_time_left -= Clock::now() - started;

    if (m_bytes_per_second > 0) {
        m_time_left += duration_cast<Clock::duration>(duration<double>(
            static_cast<double>(bytes) / static_cast<double>(m_bytes_per_second)));
    }
}

} // namespace web
