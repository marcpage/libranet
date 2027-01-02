#include "ServerThread.hpp"

#include <cstddef>
#include <exception>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

#include "Server.hpp"
#include "logger/Logger.hpp"
#include "net/Address.hpp"

using net::Address;
using std::exception;
using std::optional;
using std::size_t;
using std::string;
using std::string_view;
using std::thread;
using web::Server;

namespace {

// Has server, which the log calls name, serve until it is stopped, with
// backlog, logging why when it stops before.
void serve(Server& server, const string& name, int backlog) {
    try {
        server.start(backlog);
    } catch (const exception& error) {
        lErr << "The " + name + " stopped:" << error.what();
    }
}

} // namespace

namespace web {

ServerThread::ServerThread(string name, Address address, const Server::Limits& limits)
    : m_name(std::move(name))
    , m_server(std::move(address), limits) {}

ServerThread::~ServerThread() {
    stop();
}

void ServerThread::register_handler(string_view path, Server::RequestHandler handler,
                                    optional<size_t> max_body_bytes) {
    m_server.register_handler(path, std::move(handler), max_body_bytes);
}

void ServerThread::set_header_on_every_answer(string name, string value) {
    m_server.set_header_on_every_answer(std::move(name), std::move(value));
}

Address ServerThread::local_address() const {
    return m_server.local_address();
}

void ServerThread::start(int backlog) {
    m_thread = thread([this, backlog] {
        serve(m_server, m_name, backlog);
    });
}

void ServerThread::stop() {
    // A thread that cannot be stopped would outlive this object, so then
    // nothing is safe but to end the program, as thread's destructor
    // would.
    try {
        m_server.stop();

        if (m_thread.joinable()) {
            m_thread.join();
        }
    } catch (const exception& error) {
        lFatal << "Could not stop the " + m_name + ":" << error.what();
    }
}

} // namespace web
