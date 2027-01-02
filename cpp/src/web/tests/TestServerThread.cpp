#include <gtest/gtest.h>
#include <cstddef>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "http/Request.hpp"
#include "http/Response.hpp"
#include "net/Address.hpp"
#include "net/ISocket.hpp"
#include "net/tests/Fixtures.hpp"
#include "web/ConnectionInfo.hpp"
#include "web/Server.hpp"
#include "web/ServerThread.hpp"
#if __linux__
#include <chrono>
#include <future>
#include <utility>

#include "logger/ILogOutput.hpp"
#include "logger/Logger.hpp"

using logger::ILogOutput;
using logger::Logger;
using std::future_status;
using std::promise;
using std::string;
using std::string_view;
using std::chrono::seconds;
#endif

using fixtures::answer_to;
using fixtures::connect_when_listening;
using http::Request;
using http::Response;
using net::Address;
using net::ISocket;
using std::byte;
using std::invalid_argument;
using std::make_unique;
using std::size_t;
using std::vector;
using web::ConnectionInfo;
using web::Server;
using web::ServerThread;

namespace {

// The loopback address, at a port the system picks.
Address any_port() {
    return {"127.0.0.1", 0};
}

void answer_hello(const Request& /*request*/, Response& response,
                  ConnectionInfo& /*connection*/) {
    response.set_body("Hello");
}

// A connection the server at address has begun to answer a request on, and
// keeps open for another.
ISocket::Ptr kept_open_by(const Address& address) {
    auto connection = connect_when_listening(address);
    vector<byte> start_of_answer(1);

    connection->send_all("GET / HTTP/1.1\r\n\r\n");
    EXPECT_TRUE(connection->receive(start_of_answer));
    return connection;
}

// Reads connection until the server ends it. Throws std::system_error once
// it has waited too long for that.
void read_to_end(ISocket& connection) {
    constexpr size_t read_size = 4'096;
    vector<byte> buffer(read_size);

    while (connection.receive(buffer)) {
        buffer.resize(read_size);
    }
}

} // namespace

TEST(ServerThreadTest, ServesOnceStarted) {
    ServerThread server("test server", any_port());

    server.register_handler("/hello", answer_hello);
    server.set_header_on_every_answer("X-Test", "Kept");
    server.start();

    EXPECT_EQ(answer_to(server.local_address(),
                        "GET /hello HTTP/1.1\r\nConnection: close\r\n\r\n"),
              "HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: 5\r\n"
              "X-Request-Path: /hello\r\nX-Test: Kept\r\n\r\nHello");
}

TEST(ServerThreadTest, HoldsTheServerToItsLimits) {
    Server::Limits limits;

    limits.max_connections = 0;

    EXPECT_THROW(const ServerThread refused("test server", any_port(), limits),
                 invalid_argument);
}

TEST(ServerThreadTest, HoldsAHandlerToTheLargestBodyItTakes) {
    ServerThread server("test server", any_port());

    server.register_handler("/hello", answer_hello, 0);
    server.start();

    const auto answer = answer_to(server.local_address(),
                                  "POST /hello HTTP/1.1\r\nContent-Length: 1\r\n\r\n");

    EXPECT_EQ(answer.find("HTTP/1.1 413 Payload Too Large\r\n"), 0U) << answer;
}

TEST(ServerThreadTest, StopEndsEachConnection) {
    ServerThread server("test server", any_port());

    server.start();

    const auto connection = kept_open_by(server.local_address());

    server.stop();

    EXPECT_NO_THROW(read_to_end(*connection));
}

TEST(ServerThreadTest, StopsAgainWithoutHarm) {
    ServerThread server("test server", any_port());

    server.start();
    server.stop();

    EXPECT_NO_THROW(server.stop());
}

TEST(ServerThreadTest, StopsAsItGoes) {
    auto server = make_unique<ServerThread>("test server", any_port());

    server->start();

    const auto connection = kept_open_by(server->local_address());

    server.reset();

    EXPECT_NO_THROW(read_to_end(*connection));
}

TEST(ServerThreadTest, GoesWithoutBeingStarted) {
    auto server = make_unique<ServerThread>("test server", any_port());

    EXPECT_NO_THROW(server.reset());
}

#if __linux__

namespace {

// Gives the first line logged that says a server stopped.
class StopOutput : public ILogOutput {
public:
    explicit StopOutput(promise<string> line)
        : m_line(std::move(line)) {}

    void log(string_view line) override {
        if (!m_given && string_view::npos != line.find(" stopped: ")) {
            m_given = true;
            m_line.set_value(string(line));
        }
    }

private:
    promise<string> m_line;
    bool m_given = false;
};

} // namespace

// Linux binds two sockets to a port while neither listens, and once one does,
// the other cannot. macOS does not bind the second.
TEST(ServerThreadTest, LogsWhyTheServerItNamesStopped) {
    constexpr auto log_timeout = seconds(30);
    ServerThread first("first server", any_port());
    ServerThread second("second server", first.local_address());
    promise<string> stopped;
    auto line = stopped.get_future();

    Logger::add_output(make_unique<StopOutput>(std::move(stopped)));
    Logger::reset_levels(Logger::Level::Error);
    first.start();
    (void)connect_when_listening(first.local_address());
    second.start();

    const auto status = line.wait_for(log_timeout);

    Logger::remove_all_outputs();

    ASSERT_EQ(status, future_status::ready);
    EXPECT_NE(line.get().find("The second server stopped: "), string::npos);
}

#endif // __linux__
