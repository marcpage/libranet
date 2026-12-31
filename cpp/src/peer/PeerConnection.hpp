#pragma once

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <exception>
#include <functional>
#include <future>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>

#include "http/Request.hpp"
#include "http/Response.hpp"
#include "io/MeteredReader.hpp"
#include "net/Address.hpp"
#include "net/ISocket.hpp"

namespace peer {

// One outgoing HTTP/1.1 connection to a node, with requests sent one after
// another without waiting for each answer (RFC 9112 §9.3.2). Anything that
// leaves later answers in doubt closes it, failing every request waiting.
// Each request sent is logged, at Info, once it is answered or fails.
class PeerConnection {
public:
    using Milliseconds = std::chrono::milliseconds;
    // Called once an answer has come, or failed, from the thread reading, which
    // it must not hold up; nor may it throw, or close the connection.
    using Answered = std::function<void()>;
    // Called, as Answered is, with how many bytes came each time some do while
    // the answer is the next due, and so not while it waits behind another.
    using Receiving = std::function<void(std::size_t bytes)>;

    // The connection closed before the answer came, or before it was sent.
    class Closed : public std::runtime_error {
    public:
        using std::runtime_error::runtime_error;
    };

    // The Python node's.
    static constexpr Milliseconds default_connect_timeout_ms{std::chrono::seconds(10)};
    static constexpr Milliseconds default_request_timeout_ms{std::chrono::seconds(30)};

    struct Limits {
        Milliseconds connect_timeout_ms{default_connect_timeout_ms};
        // How long the node may take to be sent a request, and then to send its
        // whole answer, from when the answer before it came.
        Milliseconds request_timeout_ms{default_request_timeout_ms};
        http::Response::Limits answer;
    };

    // The fewest bytes a second, on average, at which the largest answer limits
    // allow comes within their request timeout, which must be positive.
    [[nodiscard]] static std::size_t slowest_in_time(const Limits& limits);

    // Throws std::invalid_argument for a timeout that is not positive;
    // std::system_error when no connection is made in time, or is refused; and
    // std::runtime_error when the host cannot be resolved.
    PeerConnection(net::Address address, const Limits& limits);
    ~PeerConnection();

    // The answer fails with what closed the connection, for the oldest request
    // waiting, and with Closed for the others. Throws Closed once the
    // connection is closed, and std::invalid_argument for a request whose
    // answer could not be told from the next one's.
    [[nodiscard]] std::future<http::Response> send(http::Request request,
                                                   Answered answered = nullptr,
                                                   Receiving receiving = nullptr);

    [[nodiscard]] const net::Address& address() const noexcept;
    [[nodiscard]] bool is_open() const;
    // Answering with Connection: close, but not with 401, for a signature.
    [[nodiscard]] bool was_turned_away() const;

    // Fails every request still waiting, and waits for its threads.
    void close();

    PeerConnection(const PeerConnection&) = delete;
    PeerConnection& operator=(const PeerConnection&) = delete;
    PeerConnection(PeerConnection&&) = delete;
    PeerConnection& operator=(PeerConnection&&) = delete;

private:
    using Clock = std::chrono::steady_clock;

    struct PendingRequest {
        std::string request_line; // Its method and target, as logged
        bool is_search{false};    // Whether its answer is logged at Debug
        std::promise<http::Response> answer;
        Answered answered;
        Receiving receiving;
    };

    // Mistaken: cppcheck loses the constructors in files `using` the class.
    // cppcheck-suppress uninitMemberVarPrivate
    net::Address m_address;
    Limits m_limits;
    net::ISocket::Ptr m_socket;
    mutable std::mutex m_mutex;
    std::condition_variable m_send_ready;      // A request was queued, or it closed
    std::deque<std::string> m_unsent_requests; // Guarded by m_mutex
    // Guarded by m_mutex: oldest first, sent or not.
    std::deque<PendingRequest> m_pending_requests;
    Clock::time_point m_oldest_due_since; // Guarded by m_mutex
    bool m_closed{false};                 // Guarded by m_mutex
    bool m_turned_away{false};            // Guarded by m_mutex
    std::exception_ptr m_failure;         // Guarded by m_mutex: why it closed
    std::mutex m_join_mutex;              // Held while close() joins the threads
    std::thread m_sender;
    std::thread m_reader;

    void _send_all();
    [[nodiscard]] std::optional<std::string> _next_to_send();
    void _read_all();
    [[nodiscard]] bool _read_answer(io::MeteredReader& reader);
    [[nodiscard]] std::optional<std::size_t> _receive(std::byte* data, std::size_t size);
    [[nodiscard]] Milliseconds _time_left() const;
    void _note_received(std::size_t bytes) const;
    void _note_sent();
    [[nodiscard]] PendingRequest _take_oldest_pending();
    void _close_for(const std::exception_ptr& failure, bool turned_away = false);
    void _fail_pending();
    static void _give(PendingRequest& request, http::Response response);
    static void _fail(PendingRequest& request, const std::exception_ptr& failure);
};

} // namespace peer
