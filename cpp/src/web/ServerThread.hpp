#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <thread>

#include "Server.hpp"
#include "net/Address.hpp"

namespace web {

class ServerThread {
public:
    // The log calls the server name, as in "The web server stopped". Throws
    // what Server's constructor does.
    ServerThread(std::string name, net::Address address, const Server::Limits& limits = {});
    // As stop() does.
    ~ServerThread();

    // These are Server's, the first two for before start().
    void register_handler(std::string_view path, Server::RequestHandler handler,
                          std::optional<std::size_t> max_body_bytes = std::nullopt);
    void set_header_on_every_answer(std::string name, std::string value);
    [[nodiscard]] net::Address local_address() const;

    // Once. Should the server stop before stop() is called, why is logged.
    void start(int backlog = Server::default_backlog);
    // Ends every connection, and waits for the threads, so no handler may
    // call it. Ends the program if it cannot.
    void stop();

    // Its thread holds this object, so it is neither copied nor moved.
    ServerThread(const ServerThread&) = delete;
    ServerThread& operator=(const ServerThread&) = delete;
    ServerThread(ServerThread&&) = delete;
    ServerThread& operator=(ServerThread&&) = delete;

private:
    std::string m_name;
    Server m_server;
    std::thread m_thread;
};

} // namespace web
