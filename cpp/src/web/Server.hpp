#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <functional>
#include <list>
#include <mutex>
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
    // For start().
    static constexpr int default_backlog = 128;

    struct Limits {
        // At least one. Those beyond it wait until one closes.
        std::size_t max_connections{default_max_connections};
        // Without sending or taking a byte; zero for no limit.
        std::chrono::milliseconds idle_timeout_ms{default_idle_timeout_ms};
        // A request's line and headers, line ends included: beyond it, 414 or
        // 431.
        std::size_t max_head_bytes{default_max_head_bytes};
        // A larger body is answered 413, and not read.
        std::size_t max_body_bytes{default_max_body_bytes};
    };

    explicit Server(net::Address address);
    // Throws std::invalid_argument if limits allows no connection.
    Server(net::Address address, const Limits& limits);

    // Before start(). Handlers are called from the threads serving
    // connections, several at once.
    void register_handler(std::string_view path, RequestHandler handler);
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
    std::list<Client> m_connections;   // Guarded by m_mutex
    std::unordered_map<std::string, RequestHandler> m_handlers;
    std::vector<std::pair<std::string, std::string>> m_every_answer_headers;

    [[nodiscard]] bool _listen(int backlog);
    // Call with m_mutex locked.
    [[nodiscard]] std::size_t _open_connections() const;
    [[nodiscard]] bool _wait_for_room();
    void _rest_after(const std::system_error& error);
    void _wake();
    void _serve(net::ISocket::Ptr client);
    void _answer_requests(Client& client);
    void _end_all();
};

} // namespace web
