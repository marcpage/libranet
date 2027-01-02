#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <functional>
#include <list>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include "ConnectionInfo.hpp"
#include "http/Headers.hpp"
#include "http/Request.hpp"
#include "http/Response.hpp"
#include "net/Address.hpp"
#include "net/ISocket.hpp"
#include "types/Constants.hpp"

namespace web {

// An HTTP/1.1 server, with a thread for each connection. Each answer names the
// path and query it answers in X-Request-Path, and is logged at Info.
class Server {
public:
    using RequestHandler = std::function<void(
        const http::Request& request, http::Response& response, ConnectionInfo& connection)>;

    // Four times the 32 connections a Python node keeps to its peers; longer
    // than a peer waits between reads of the seek list (30 seconds); as many
    // bytes as the Python node takes in a line; and the largest block, 1 MiB.
    static constexpr std::size_t default_max_connections = 128;
    static constexpr std::chrono::milliseconds default_idle_timeout_ms{std::chrono::seconds(60)};
    static constexpr std::size_t default_max_head_bytes = http::Headers::default_max_head_bytes;
    static constexpr std::size_t default_max_body_bytes = http::Headers::default_max_body_bytes;
    // As many as the 32 nodes a home router may keep behind one address, each
    // keeping one to this node.
    static constexpr std::size_t default_max_connections_per_address = 32;
    static constexpr std::chrono::milliseconds default_head_timeout_ms{std::chrono::seconds(20)};
    // Slower than any link a node is of use on; a lost packet or two takes
    // less than the grace.
    static constexpr std::size_t default_min_bytes_per_second = 1 * types::Kilobyte;
    static constexpr std::chrono::milliseconds default_slow_grace_ms{std::chrono::seconds(20)};
    // For start().
    static constexpr int default_backlog = 128;

    struct Limits {
        // At least one. For another, the one that has waited longest for its
        // next request is closed; where none waits, it waits for one to.
        std::size_t max_connections{default_max_connections};
        // At least one. Those beyond it are closed unanswered. IPv6 addresses
        // of one /64 count as one. Loopback is not limited.
        std::size_t max_connections_per_address{default_max_connections_per_address};
        // Without sending or taking a byte; zero for no limit.
        std::chrono::milliseconds idle_timeout_ms{default_idle_timeout_ms};
        // More than zero. From the first byte of a request to the blank line
        // that ends its headers.
        std::chrono::milliseconds head_timeout_ms{default_head_timeout_ms};
        // At least one. The slowest a client may send a body, or take an
        // answer, on average, once slow_grace_ms has passed. The server's own
        // delays do not count.
        std::size_t min_bytes_per_second{default_min_bytes_per_second};
        // More than zero.
        std::chrono::milliseconds slow_grace_ms{default_slow_grace_ms};
        // A request's line and headers, line ends included: beyond it, 414 or
        // 431.
        std::size_t max_head_bytes{default_max_head_bytes};
        // A larger body is answered 413, and not read.
        std::size_t max_body_bytes{default_max_body_bytes};
    };

    struct Registered {
        RequestHandler handler;
        std::size_t max_body_bytes{default_max_body_bytes};
    };

    explicit Server(net::Address address);
    // Throws std::invalid_argument if limits allows no connection, or a client
    // no time.
    Server(net::Address address, const Limits& limits);

    // Before start(). Handlers are called from the threads serving
    // connections, several at once. A request the handler is for may have a
    // body of max_body_bytes, more or less than the limits', which stand where
    // it is not given.
    void register_handler(std::string_view path, RequestHandler handler,
                          std::optional<std::size_t> max_body_bytes = std::nullopt);
    // Before start(). Every answer carries the header, in place of any its
    // handler gave, the server's own among them.
    void set_header_on_every_answer(std::string name, std::string value);
    [[nodiscard]] net::Address local_address() const;
    // Serves until stop(), then ends every connection and waits for its
    // threads; at once if stop() was called before.
    void start(int backlog);
    // Any thread may call it, a handler's among them.
    void stop();

    ~Server() = default;

    Server(const Server&) = delete;
    Server& operator=(const Server&) = delete;
    Server(Server&&) = delete;
    Server& operator=(Server&&) = delete;

private:
    struct Client {
        net::ISocket::Ptr socket; // Null once the thread has closed it
        std::thread thread;
        // Whose connections are limited together; nothing for loopback.
        std::optional<std::string> network;
        // Since when it has waited for a request; nothing while it has one.
        std::optional<std::chrono::steady_clock::time_point> idle_since;
        bool ended{false}; // To make room, though its thread may not have closed it yet
    };

    net::Address m_address;
    Limits m_limits;
    net::ISocket::Ptr m_listener;
    net::Address m_wake_address;       // Where stop() connects, to wake accept()
    std::atomic<bool> m_running{true}; // False once stop() is called
    std::mutex m_mutex;                // Orders stop() with start()
    std::condition_variable m_changed; // A connection closed, stop() was called,
                                       // or start() is to return
    bool m_listening{false};           // Guarded by m_mutex
    bool m_resting{false};             // Since accept() last failed; start()'s thread's own
    std::list<Client> m_connections;   // Guarded by m_mutex, but for each thread's own socket
    std::unordered_map<std::string, Registered> m_handlers;
    std::vector<std::pair<std::string, std::string>> m_every_answer_headers;

    [[nodiscard]] bool _listen(int backlog);
    // Call with m_mutex locked.
    [[nodiscard]] std::size_t _open_connections() const;
    [[nodiscard]] std::size_t _connections_from(const std::string& network) const;
    [[nodiscard]] Client* _longest_idle();
    [[nodiscard]] bool _make_room(std::unique_lock<std::mutex>& lock);

    [[nodiscard]] bool _join_closed();
    void _rest_after(const std::system_error& error);
    void _wake();
    void _serve(net::ISocket::Ptr client);
    void _answer_requests(Client& client);
    void _set_idle(Client& client);
    void _set_busy(Client& client);
    void _end_all();
};

} // namespace web
