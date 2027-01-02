#include <gtest/gtest.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <future>
#include <initializer_list>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include <sys/resource.h>

#include "http/Request.hpp"
#include "http/Response.hpp"
#include "http/ResponseCode.hpp"
#include "io/IReader.hpp"
#include "io/SocketReader.hpp"
#include "logger/ILogOutput.hpp"
#include "logger/Logger.hpp"
#include "net/Address.hpp"
#include "net/ISocket.hpp"
#include "net/tests/Fixtures.hpp"
#include "storage/Identifier.hpp"
#include "types/Constants.hpp"
#include "types/Converter.hpp"
#include "web/ConnectionInfo.hpp"
#include "web/Server.hpp"

using fixtures::connect_when_listening;
using fixtures::own_address;
using http::Request;
using http::Response;
using http::ResponseCode;
using io::IReader;
using io::SocketReader;
using logger::ILogOutput;
using logger::Logger;
using net::Address;
using net::ISocket;
using std::all_of;
using std::async;
using std::atomic;
using std::byte;
using std::copy;
using std::count_if;
using std::future_status;
using std::initializer_list;
using std::invalid_argument;
using std::launch;
using std::make_shared;
using std::make_unique;
using std::min;
using std::mutex;
using std::nullopt;
using std::optional;
using std::promise;
using std::runtime_error;
using std::scoped_lock;
using std::shared_ptr;
using std::size_t;
using std::stoul;
using std::string;
using std::string_view;
using std::system_error;
using std::thread;
using std::to_string;
using std::uint8_t;
using std::unique_ptr;
using std::vector;
using std::chrono::milliseconds;
using std::chrono::seconds;
using std::this_thread::sleep_for;
using storage::Identifier;
using testing::Test;
using types::Converter;
using types::Megabyte;
using web::ConnectionInfo;
using web::Server;

namespace {

// The connections the system queues until the server takes them.
constexpr auto backlog = 8;

// How long to wait, at most, for the server to send what a test reads, so
// that a test fails rather than waits forever when it sends nothing.
constexpr auto answer_timeout = seconds(10);

// How many bytes to read from a connection at a time.
constexpr size_t read_size = 4'096;

// The problem details (HttpApi §17) the server answers with: to a request
// it cannot read, for a path with no handler, when a handler throws, to a
// request line or headers past the limit, to a body sent with a
// Transfer-Encoding, and to a body past the default limit.
constexpr string_view bad_request =
    R"({"detail":"The request could not be read.","status":400,)"
    R"("title":"Bad Request","type":"about:blank"})";
constexpr string_view not_found =
    R"({"detail":"No resource exists at this path.","status":404,)"
    R"("title":"Not Found","type":"about:blank"})";
constexpr string_view internal_server_error =
    R"({"detail":"The request could not be answered.","status":500,)"
    R"("title":"Internal Server Error","type":"about:blank"})";
constexpr string_view uri_too_long =
    R"({"detail":"The request line is longer than the server reads.","status":414,)"
    R"("title":"URI Too Long","type":"about:blank"})";
constexpr string_view headers_too_large =
    R"({"detail":"The request's headers are longer than the server reads.","status":431,)"
    R"("title":"Request Header Fields Too Large","type":"about:blank"})";
constexpr string_view not_implemented =
    R"({"detail":"A body sent with a Transfer-Encoding cannot be read.","status":501,)"
    R"("title":"Not Implemented","type":"about:blank"})";
constexpr string_view too_large =
    R"({"detail":"The request's body is larger than 1048576 bytes, the most the server takes.",)"
    R"("status":413,"title":"Content too large",)"
    R"("type":"https://libranet.org/problems/content-too-large"})";

// The problem details for a body past a limit of max_bytes.
string too_large_past(size_t max_bytes) {
    return R"({"detail":"The request's body is larger than )" + to_string(max_bytes)
           + R"( bytes, the most the server takes.",)"
             R"("status":413,"title":"Content too large",)"
             R"("type":"https://libranet.org/problems/content-too-large"})";
}

// The id of a node, the identifier of its public key (HttpApi §11.2): here
// the SHA-256 of nothing.
constexpr string_view node_id =
    "sha256/e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855";

// All the server sends on connection, until it closes it.
string read_all(ISocket& connection) {
    string text;
    vector<byte> buffer(read_size);

    while (connection.receive(buffer)) {
        text += Converter::text_of(buffer);
        buffer.resize(read_size);
    }

    return text;
}

// The status line and headers of the next answer the server sends on
// connection, or what it sends of them, if it closes the connection first.
string read_head(ISocket& connection) {
    SocketReader reader(connection);
    string text;

    while (true) {
        const auto line = reader.read_until('\n');

        text += line;

        if (line.empty() || "\r\n" == line) {
            break;
        }
    }

    return text;
}

// The next answer the server sends on connection: its head, and as many
// bytes of body as its Content-Length gives.
string read_answer(ISocket& connection) {
    constexpr string_view length_header = "\r\nContent-Length: ";
    auto text = read_head(connection);
    const auto found = text.find(length_header);

    if (string::npos != found) {
        const auto length = stoul(text.substr(found + length_header.size()));

        text += Converter::text_of(SocketReader(connection).read_exact(length));
    }

    return text;
}

// What the server at address answers to request, sent on a connection of its
// own, which is closed once the answer is read.
string ask(const Address& address, string_view request) {
    const auto connection = connect_when_listening(address);

    connection->send_all(request);
    return read_answer(*connection);
}

// All the server at address sends after request, sent on a connection of its
// own, until it closes the connection. The server reads all of each request
// sent here, so that it closes the connection with nothing left unread,
// which would reset it.
string ask_until_closed(const Address& address, string_view request) {
    const auto connection = connect_when_listening(address);

    connection->send_all(request);
    return read_all(*connection);
}

// A request for target, with no headers.
string get(string_view target) {
    return "GET " + string(target) + " HTTP/1.1\r\n\r\n";
}

// The server's answer, as status says, with body, to a request for target on
// a connection it keeps open.
string answer(string_view status, string_view target, string_view body) {
    return "HTTP/1.1 " + string(status) + "\r\nContent-Length: "
           + to_string(body.size()) + "\r\nX-Request-Path: " + string(target)
           + "\r\n\r\n" + string(body);
}

// The server's answer, as status says, with problem details, to a request
// for target on a connection it keeps open.
string problem(string_view status, string_view target,
               string_view details) {
    return "HTTP/1.1 " + string(status) + "\r\nContent-Length: "
           + to_string(details.size())
           + "\r\nContent-Type: application/problem+json\r\nX-Request-Path: "
           + string(target) + "\r\n\r\n" + string(details);
}

// The server's answer, as status says, with problem details, to a request it
// refuses, closing the connection after it. A request whose line it cannot
// read has no target to name, given as "".
string refusal(string_view status, string_view target,
               string_view details) {
    string text = "HTTP/1.1 " + string(status)
                  + "\r\nConnection: close\r\nContent-Length: "
                  + to_string(details.size())
                  + "\r\nContent-Type: application/problem+json\r\n";

    if (!target.empty()) {
        text += "X-Request-Path: " + string(target) + "\r\n";
    }

    return text + "\r\n" + string(details);
}

// A handler that answers with body.
Server::RequestHandler answer_with(string body) {
    return [body = std::move(body)](const Request& /*request*/, Response& response,
                                    ConnectionInfo& /*connection*/) {
        response.set_body(body);
    };
}

// A handler that answers with the request's body.
void echo(const Request& request, Response& response, ConnectionInfo& /*connection*/) {
    response.set_body(string(request.body()));
}

// A reader of the text it is given, at most max_chunk bytes a read, which
// then ends, or throws.
class ChunkReader final : public IReader {
public:
    static constexpr size_t max_chunk = 1'000;

    enum class AtEnd : uint8_t {
        Ends,
        Throws,
    };

    explicit ChunkReader(string text, AtEnd at_end = AtEnd::Ends)
        : m_text(std::move(text))
        , m_at_end(at_end) {}

    [[nodiscard]] optional<size_t> read_some(byte* data,
                                             size_t size) override {
        if (m_position >= m_text.size()) {
            if (AtEnd::Throws == m_at_end) {
                throw runtime_error("The part did not arrive.");
            }

            return nullopt;
        }

        const auto piece = Converter::bytes_of(
            string_view(m_text).substr(m_position, min(size, max_chunk)));

        copy(piece.begin(), piece.end(), data);
        m_position += piece.size();
        return piece.size();
    }

private:
    string m_text;
    AtEnd m_at_end;
    size_t m_position{0};
};

// A reader of one byte at a time, each later than limits_for_holding() lets a
// client be.
class LateReader final : public IReader {
public:
    [[nodiscard]] optional<size_t> read_some(byte* data, size_t /*size*/) override {
        constexpr auto late = milliseconds(700);

        sleep_for(late);
        *data = byte{'x'};
        return 1;
    }
};

// A handler that answers with length bytes of text, read as they are sent.
Server::RequestHandler answer_reading(string text, size_t length,
                                      ChunkReader::AtEnd at_end = ChunkReader::AtEnd::Ends) {
    return [text = std::move(text), length, at_end](const Request& /*request*/,
                                                    Response& /*response*/,
                                                    ConnectionInfo& connection) {
        connection.send_body(make_unique<ChunkReader>(text, at_end), length);
    };
}

// A handler that throws, as storage's does for a signed request for /data/x,
// whose identifier has no hash.
void throw_invalid_identifier(const Request& /*request*/, Response& /*response*/,
                              ConnectionInfo& /*connection*/) {
    throw invalid_argument("Invalid identifier format: missing hash component.");
}

// A handler that answers with where the connection came from.
void answer_with_remote_address(
    const Request& /*request*/, Response& response,
    ConnectionInfo& connection) { // cppcheck-suppress constParameterCallback
    response.set_body(connection.remote_address().to_string());
}

// A handler that answers with where the connection reached.
void answer_with_local_address(
    const Request& /*request*/, Response& response,
    ConnectionInfo& connection) { // cppcheck-suppress constParameterCallback
    response.set_body(connection.local_address().to_string());
}

// A handler that answers with how many requests the connection has carried.
void answer_with_requests(const Request& /*request*/, Response& response,
                          ConnectionInfo& connection) { // cppcheck-suppress constParameterCallback
    response.set_body(to_string(connection.request_count()));
}

// A handler that has the connection carry node_id's signature, as one
// checking signatures will once it has verified one.
void sign_as_node(const Request& /*request*/, Response& /*response*/, ConnectionInfo& connection) {
    connection.set_node(Identifier::parse(node_id));
}

// A handler that answers with the node whose signature the connection
// carries, or "none".
void answer_with_node(const Request& /*request*/, Response& response,
                      ConnectionInfo& connection) { // cppcheck-suppress constParameterCallback
    const auto& node = connection.node();

    response.set_body(node.has_value() ? node->to_string() : "none");
}

// A handler that has the connection closed once it is answered with "Bye".
void close_after_bye(const Request& /*request*/, Response& response, ConnectionInfo& connection) {
    connection.close_after_answer();
    response.set_body("Bye");
}

// A handler that stops server.
Server::RequestHandler stopping(Server& server) {
    return [&server](const Request& /*request*/, Response& /*response*/,
                     ConnectionInfo& /*connection*/) {
        server.stop();
    };
}

// The server's limits in the tests of clients that hold connections: room for
// two, and little time to be slow in. All come from loopback, which the limit
// for each address leaves out, and no other.
Server::Limits limits_for_holding() {
    constexpr auto slowest = milliseconds(500);
    constexpr size_t min_speed = 1'000;
    Server::Limits limits;

    limits.max_connections = 2;
    limits.max_connections_per_address = 1;
    limits.head_timeout_ms = slowest;
    limits.min_bytes_per_second = min_speed;
    limits.slow_grace_ms = slowest;
    return limits;
}

// A client that holds each of count connections, on which it sends start and
// then a byte at a time, slowly, until the server closes it or this goes.
class SlowSender {
public:
    SlowSender(const Address& address, size_t count, string_view start) {
        for (size_t index = 0; index < count; ++index) {
            m_connections.push_back(connect_when_listening(address));
            m_connections.back()->send_all(start);
        }

        m_thread = thread([this] {
            while (!m_stopping) {
                _send_a_byte_on_each();
                sleep_for(interval);
            }
        });
    }

    ~SlowSender() {
        m_stopping = true;
        m_thread.join();
    }

    SlowSender(const SlowSender&) = delete;
    SlowSender& operator=(const SlowSender&) = delete;
    SlowSender(SlowSender&&) = delete;
    SlowSender& operator=(SlowSender&&) = delete;

private:
    static constexpr auto interval = milliseconds(20);

    vector<ISocket::Ptr> m_connections;
    atomic<bool> m_stopping{false};
    thread m_thread;

    void _send_a_byte_on_each() const {
        for (const auto& connection : m_connections) {
            try {
                connection->send_all("x");
                // The server has closed this one, as it is to.
                // NOLINTNEXTLINE(bugprone-empty-catch)
            } catch (const system_error&) {
            }
        }
    }
};

// What the server at address answers another client that asks for /hello,
// which fails the test where it waits for longer than answer_timeout.
string ask_as_another(const Address& address) {
    const auto connection = connect_when_listening(address);

    connection->set_receive_timeout(answer_timeout);
    connection->send_all(get("/hello"));
    return read_answer(*connection);
}

// Keeps the process from opening another descriptor, until it goes.
class NoDescriptors {
public:
    NoDescriptors() {
        if (0 != ::getrlimit(RLIMIT_NOFILE, &m_before)) {
            throw runtime_error("Could not read the limit on descriptors");
        }

        auto none = m_before;

        none.rlim_cur = 0;

        if (0 != ::setrlimit(RLIMIT_NOFILE, &none)) {
            throw runtime_error("Could not lower the limit on descriptors");
        }
    }

    ~NoDescriptors() {
        (void)::setrlimit(RLIMIT_NOFILE, &m_before);
    }

    NoDescriptors(const NoDescriptors&) = delete;
    NoDescriptors& operator=(const NoDescriptors&) = delete;
    NoDescriptors(NoDescriptors&&) = delete;
    NoDescriptors& operator=(NoDescriptors&&) = delete;

private:
    rlimit m_before{};
};

// A server on the loopback address, at a port the system picks, which a test
// starts on a thread of its own once it has registered its handlers.
class ServerTest : public Test {
protected:
    ServerTest();

    void TearDown() override;

    // Makes the server again, with limits, before its handlers are
    // registered.
    void limit(const Server::Limits& limits, const string& host = "127.0.0.1");
    // Makes the server again, at endpoint, before its handlers are
    // registered.
    void bind(const Address& endpoint);

    [[nodiscard]] Server& server() noexcept;
    [[nodiscard]] const Address& address() const noexcept;

    void start();
    void stop();
    // Waits for start() to return, once stop() has been called.
    void join();

private:
    unique_ptr<Server> m_server;
    Address m_address;
    thread m_thread;
};

ServerTest::ServerTest()
    : m_server(make_unique<Server>(Address("127.0.0.1", 0)))
    , m_address(m_server->local_address()) {}

void ServerTest::TearDown() {
    stop();
}

void ServerTest::limit(const Server::Limits& limits, const string& host) {
    m_server = make_unique<Server>(Address(host, 0), limits);
    m_address = m_server->local_address();
}

void ServerTest::bind(const Address& endpoint) {
    m_server = make_unique<Server>(endpoint);
    m_address = m_server->local_address();
}

Server& ServerTest::server() noexcept {
    return *m_server;
}

const Address& ServerTest::address() const noexcept {
    return m_address;
}

void ServerTest::start() {
    m_thread = thread([this] {
        m_server->start(backlog);
    });
}

void ServerTest::stop() {
    if (!m_thread.joinable()) {
        return;
    }

    m_server->stop();
    m_thread.join();
}

void ServerTest::join() {
    m_thread.join();
}

// The lines the log writes, from any thread.
struct KeptLines {
    mutex lock;
    vector<string> lines;
};

// Keeps each line it is given, behind a lock, as the server logs from the
// threads serving its connections.
class LockedOutput : public ILogOutput {
public:
    explicit LockedOutput(shared_ptr<KeptLines> kept)
        : m_kept(std::move(kept)) {}

    void log(string_view line) override {
        const scoped_lock guard(m_kept->lock);

        m_kept->lines.emplace_back(line);
    }

private:
    shared_ptr<KeptLines> m_kept;
};

// A server, as ServerTest has, that keeps what is logged at Info and above.
class LoggedServerTest : public ServerTest {
protected:
    void SetUp() override {
        Logger::remove_all_outputs();
        Logger::add_output(make_unique<LockedOutput>(m_kept));
        Logger::reset_levels(Logger::Level::Info);
    }

    void TearDown() override {
        ServerTest::TearDown();
        Logger::remove_all_outputs();
    }

    // Whether a line logged has each of texts.
    [[nodiscard]] bool logged(initializer_list<string_view> texts) const {
        return 0 < times_logged(texts);
    }

    // How many of the lines logged have each of texts.
    [[nodiscard]] size_t times_logged(initializer_list<string_view> texts) const {
        const scoped_lock guard(m_kept->lock);

        const auto count = count_if(m_kept->lines.begin(), m_kept->lines.end(),
                                    [texts](const string& line) {
            return all_of(texts.begin(), texts.end(), [&line](string_view text) {
                return string::npos != line.find(text);
            });
        });

        return static_cast<size_t>(count);
    }

private:
    shared_ptr<KeptLines> m_kept = make_shared<KeptLines>();
};

} // namespace

TEST_F(ServerTest, LocalAddressHasThePortBound) {
    EXPECT_EQ(address().host(), "127.0.0.1");
    EXPECT_NE(address().port(), 0);
}

TEST_F(ServerTest, LimitsAllowingNoConnectionAreRefused) {
    Server::Limits limits;

    limits.max_connections = 0;

    EXPECT_THROW(const Server refused(Address("127.0.0.1", 0), limits), invalid_argument);
}

TEST_F(ServerTest, LimitsAllowingAClientNothingAreRefused) {
    Server::Limits no_connection;
    Server::Limits no_head_time;
    Server::Limits no_speed;
    Server::Limits no_grace;

    no_connection.max_connections_per_address = 0;
    no_head_time.head_timeout_ms = milliseconds::zero();
    no_speed.min_bytes_per_second = 0;
    no_grace.slow_grace_ms = milliseconds::zero();

    EXPECT_THROW(limit(no_connection), invalid_argument);
    EXPECT_THROW(limit(no_head_time), invalid_argument);
    EXPECT_THROW(limit(no_speed), invalid_argument);
    EXPECT_THROW(limit(no_grace), invalid_argument);
}

TEST_F(ServerTest, HandlerForThePathAnswers) {
    server().register_handler("/hello", answer_with("Hello"));
    start();

    EXPECT_EQ(ask(address(), get("/hello")),
              "HTTP/1.1 200 OK\r\nContent-Length: 5\r\nX-Request-Path: /hello\r\n\r\nHello");
}

// A path no handler is registered for goes to the handler for the longest
// path it is under: one it starts with, whole segments at a time.
TEST_F(ServerTest, LongestPathAtTheStartChoosesTheHandler) {
    server().register_handler("/a", answer_with("a"));
    server().register_handler("/a/b", answer_with("a/b"));
    start();

    EXPECT_EQ(ask(address(), get("/a")), answer("200 OK", "/a", "a"));
    EXPECT_EQ(ask(address(), get("/a/b/c")), answer("200 OK", "/a/b/c", "a/b"));
    EXPECT_EQ(ask(address(), get("/a/c")), answer("200 OK", "/a/c", "a"));
    EXPECT_EQ(ask(address(), get("/a/bc")), answer("200 OK", "/a/bc", "a"));
}

TEST_F(ServerTest, PathWithNoHandlerIsNotFound) {
    start();

    EXPECT_EQ(ask(address(), get("/missing")), problem("404 Not Found", "/missing", not_found));
}

// A URI that only starts with the letters of a path, as /database does with
// /data, is not under it.
TEST_F(ServerTest, PathIsNotAPrefixOfALongerName) {
    server().register_handler("/data", answer_with("data"));
    start();

    EXPECT_EQ(ask(address(), get("/database")), problem("404 Not Found", "/database", not_found));
    EXPECT_EQ(ask(address(), get("/data-set")), problem("404 Not Found", "/data-set", not_found));
    EXPECT_EQ(ask(address(), get("/dat")), problem("404 Not Found", "/dat", not_found));
}

TEST_F(ServerTest, PathHandlesWhatIsBelowIt) {
    server().register_handler("/data", answer_with("data"));
    start();

    EXPECT_EQ(ask(address(), get("/data/")), answer("200 OK", "/data/", "data"));
    EXPECT_EQ(ask(address(), get("/data/abc")), answer("200 OK", "/data/abc", "data"));
    EXPECT_EQ(ask(address(), get("/data?key=value")),
              answer("200 OK", "/data?key=value", "data"));
}

// A path that ends in a slash has every URI that starts with it.
TEST_F(ServerTest, PathEndingInSlashHandlesEverythingStartingWithIt) {
    server().register_handler("/", answer_with("root"));
    server().register_handler("/files/", answer_with("files"));
    start();

    EXPECT_EQ(ask(address(), get("/database")), answer("200 OK", "/database", "root"));
    EXPECT_EQ(ask(address(), get("/files/abc")), answer("200 OK", "/files/abc", "files"));
    EXPECT_EQ(ask(address(), get("/files")), answer("200 OK", "/files", "root"));
    EXPECT_EQ(ask(address(), get("/filesystem")), answer("200 OK", "/filesystem", "root"));
}

TEST_F(ServerTest, HandlerReadsTheHeadersAndBody) {
    server().register_handler("/echo", [](const Request& request, Response& response,
                                          ConnectionInfo& /*connection*/) {
        response.headers().set("X-Test", request.headers().get("X-Test", ""));
        response.set_body(string(request.method()) + " " + string(request.body()));
    });
    start();

    EXPECT_EQ(ask(address(),
                  "POST /echo HTTP/1.1\r\nX-Test: value\r\nContent-Length: 5\r\n\r\nhello"),
              "HTTP/1.1 200 OK\r\nContent-Length: 10\r\nX-Request-Path: /echo\r\nX-Test: value\r\n"
              "\r\nPOST hello");
}

// One connection carries one request after another.
TEST_F(ServerTest, ConnectionStaysOpenForTheNextRequest) {
    server().register_handler("/a", answer_with("a"));
    server().register_handler("/b", answer_with("b"));
    start();

    const auto connection = connect_when_listening(address());

    connection->send_all(get("/a"));
    EXPECT_EQ(read_answer(*connection), answer("200 OK", "/a", "a"));
    connection->send_all(get("/b"));
    EXPECT_EQ(read_answer(*connection), answer("200 OK", "/b", "b"));
}

// Requests sent without waiting for their answers are answered in the order
// they came, the slower first.
TEST_F(ServerTest, RequestsSentWithoutWaitingAreAnsweredInOrder) {
    constexpr auto slow = milliseconds(50);

    server().register_handler("/slow", [slow](const Request& /*request*/, Response& response,
                                              ConnectionInfo& /*connection*/) {
        sleep_for(slow);
        response.set_body("slow");
    });
    server().register_handler("/fast", answer_with("fast"));
    start();

    const auto connection = connect_when_listening(address());

    connection->send_all(get("/slow") + get("/fast") + get("/slow?again"));
    EXPECT_EQ(read_answer(*connection), answer("200 OK", "/slow", "slow"));
    EXPECT_EQ(read_answer(*connection), answer("200 OK", "/fast", "fast"));
    EXPECT_EQ(read_answer(*connection), answer("200 OK", "/slow?again", "slow"));
}

// A request saying Connection: close, alone or in a list, in any case, is
// answered so, and its connection then closed.
TEST_F(ServerTest, RequestSayingCloseClosesTheConnection) {
    server().register_handler("/hello", answer_with("Hello"));
    start();

    EXPECT_EQ(ask_until_closed(address(), "GET /hello HTTP/1.1\r\nConnection: close\r\n\r\n"),
              "HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: 5\r\n"
              "X-Request-Path: /hello\r\n\r\nHello");
    EXPECT_EQ(ask_until_closed(address(),
                               "GET /hello HTTP/1.1\r\nConnection: Upgrade, Close\r\n\r\n"),
              "HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: 5\r\n"
              "X-Request-Path: /hello\r\n\r\nHello");
}

TEST_F(ServerTest, HandlerSayingCloseClosesTheConnection) {
    server().register_handler("/bye", [](const Request& /*request*/, Response& response,
                                         ConnectionInfo& /*connection*/) {
        response.headers().set("Connection", "close");
        response.set_body("Bye");
    });
    start();

    EXPECT_EQ(ask_until_closed(address(), get("/bye")),
              "HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: 3\r\n"
              "X-Request-Path: /bye\r\n\r\nBye");
}

// A handler can have the connection closed once it is answered, which the
// answer says.
TEST_F(ServerTest, HandlerClosingTheConnectionClosesIt) {
    server().register_handler("/bye", close_after_bye);
    start();

    EXPECT_EQ(ask_until_closed(address(), get("/bye")),
              "HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: 3\r\n"
              "X-Request-Path: /bye\r\n\r\nBye");
}

// A handler that has the connection closed, then throws, has it closed after
// the Internal Server Error it is answered with.
TEST_F(ServerTest, HandlerClosingTheConnectionThenThrowingClosesIt) {
    server().register_handler("/bye", [](const Request& request, Response& response,
                                         ConnectionInfo& connection) {
        connection.close_after_answer();
        throw_invalid_identifier(request, response, connection);
    });
    start();

    EXPECT_EQ(ask_until_closed(address(), get("/bye")),
              refusal("500 Internal Server Error", "/bye", internal_server_error));
}

// HTTP/1.0 closes a connection after each answer by default.
TEST_F(ServerTest, Http10RequestClosesTheConnection) {
    server().register_handler("/hello", answer_with("Hello"));
    start();

    EXPECT_EQ(ask_until_closed(address(), "GET /hello HTTP/1.0\r\n\r\n"),
              "HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: 5\r\n"
              "X-Request-Path: /hello\r\n\r\nHello");
}

// The answer to a HEAD gives the length of the body a GET would have, and
// sends none of it, so the next answer on the connection is read right.
TEST_F(ServerTest, HeadIsAnsweredWithTheLengthAlone) {
    server().register_handler("/hello", answer_with("Hello"));
    start();

    const auto connection = connect_when_listening(address());

    connection->send_all("HEAD /hello HTTP/1.1\r\n\r\n" + get("/hello"));
    EXPECT_EQ(read_head(*connection),
              "HTTP/1.1 200 OK\r\nContent-Length: 5\r\nX-Request-Path: /hello\r\n\r\n");
    EXPECT_EQ(read_answer(*connection), answer("200 OK", "/hello", "Hello"));
}

// A body read as it is sent is sent whole, and no more of it than its length,
// and the connection stays open for the next request.
TEST_F(ServerTest, BodyReadAsItIsSentIsSentToItsLength) {
    constexpr size_t max_body_bytes = 200'000; // More than a piece
    const string body(max_body_bytes, 'x');

    server().register_handler("/file", answer_reading(body + "more", max_body_bytes));
    server().register_handler("/none", answer_reading("more", 0));
    server().register_handler("/hello", answer_with("Hello"));
    start();

    const auto connection = connect_when_listening(address());

    connection->send_all(get("/file") + get("/none") + get("/hello"));
    EXPECT_EQ(read_answer(*connection), answer("200 OK", "/file", body));
    EXPECT_EQ(read_answer(*connection), answer("200 OK", "/none", ""));
    EXPECT_EQ(read_answer(*connection), answer("200 OK", "/hello", "Hello"));
}

// A HEAD is answered with the length of a body read as it is sent, which is
// not read.
TEST_F(ServerTest, HeadOfABodyReadAsItIsSentIsAnsweredWithTheLengthAlone) {
    constexpr size_t max_body_bytes = 5;

    server().register_handler("/file",
                              answer_reading("", max_body_bytes, ChunkReader::AtEnd::Throws));
    server().register_handler("/hello", answer_with("Hello"));
    start();

    const auto connection = connect_when_listening(address());

    connection->send_all("HEAD /file HTTP/1.1\r\n\r\n" + get("/hello"));
    EXPECT_EQ(read_head(*connection),
              "HTTP/1.1 200 OK\r\nContent-Length: 5\r\nX-Request-Path: /file\r\n\r\n");
    EXPECT_EQ(read_answer(*connection), answer("200 OK", "/hello", "Hello"));
}

// A body read as it is sent goes with the answer it was given for alone: an
// answer that has none, or whose handler then throws, sends none of it, nor
// does the next answer on the connection.
TEST_F(ServerTest, BodyReadAsItIsSentIsNotKeptForTheNextAnswer) {
    constexpr size_t max_body_bytes = 5;

    server().register_handler("/empty", [](const Request& /*request*/, Response& response,
                                           ConnectionInfo& connection) {
        connection.send_body(make_unique<ChunkReader>("abcde"), max_body_bytes);
        response.set_status_code(ResponseCode::Status::NoContent);
    });
    server().register_handler("/data", [](const Request& request, Response& response,
                                          ConnectionInfo& connection) {
        connection.send_body(make_unique<ChunkReader>("abcde"), max_body_bytes);
        throw_invalid_identifier(request, response, connection);
    });
    server().register_handler("/hello", answer_with("Hello"));
    start();

    const auto connection = connect_when_listening(address());

    connection->send_all(get("/empty") + get("/hello") + get("/data") + get("/hello"));
    EXPECT_EQ(read_answer(*connection),
              "HTTP/1.1 204 No Content\r\nX-Request-Path: /empty\r\n\r\n");
    EXPECT_EQ(read_answer(*connection), answer("200 OK", "/hello", "Hello"));
    EXPECT_EQ(read_answer(*connection),
              problem("500 Internal Server Error", "/data", internal_server_error));
    EXPECT_EQ(read_answer(*connection), answer("200 OK", "/hello", "Hello"));
}

// A reader that ends or throws before the length it was to give ends the
// answer short, closing the connection, and the server goes on.
TEST_F(ServerTest, BodyWhoseReaderFailsClosesTheConnection) {
    constexpr size_t max_body_bytes = 5;

    server().register_handler("/ends", answer_reading("abc", max_body_bytes));
    server().register_handler("/throws",
                              answer_reading("abc", max_body_bytes, ChunkReader::AtEnd::Throws));
    server().register_handler("/hello", answer_with("Hello"));
    start();

    EXPECT_EQ(ask_until_closed(address(), get("/ends")),
              "HTTP/1.1 200 OK\r\nContent-Length: 5\r\nX-Request-Path: /ends\r\n\r\nabc");
    EXPECT_EQ(ask_until_closed(address(), get("/throws")),
              "HTTP/1.1 200 OK\r\nContent-Length: 5\r\nX-Request-Path: /throws\r\n\r\nabc");
    EXPECT_EQ(ask(address(), get("/hello")), answer("200 OK", "/hello", "Hello"));
}

// An answer with a status that has no body sends none, even if its handler
// gave one.
TEST_F(ServerTest, NoContentIsAnsweredWithoutABody) {
    server().register_handler("/empty", [](const Request& /*request*/, Response& response,
                                           ConnectionInfo& /*connection*/) {
        response.set_status_code(ResponseCode::Status::NoContent);
        response.set_body("ignored");
    });
    server().register_handler("/hello", answer_with("Hello"));
    start();

    const auto connection = connect_when_listening(address());

    connection->send_all(get("/empty") + get("/hello"));
    EXPECT_EQ(read_answer(*connection),
              "HTTP/1.1 204 No Content\r\nX-Request-Path: /empty\r\n\r\n");
    EXPECT_EQ(read_answer(*connection), answer("200 OK", "/hello", "Hello"));
}

// A request line the server cannot read names no request, and leaves where
// the next request starts in doubt, so the connection is closed.
TEST_F(ServerTest, EmptyRequestLineIsBadRequest) {
    start();

    EXPECT_EQ(ask_until_closed(address(), "\r\n"), refusal("400 Bad Request", "", bad_request));
}

// A Content-Length is digits alone.
TEST_F(ServerTest, ContentLengthNotDigitsIsBadRequest) {
    start();

    for (const auto* const length : {"five", "-1", "+5", "5 5", ""}) {
        EXPECT_EQ(ask_until_closed(address(), string("POST /x HTTP/1.1\r\nContent-Length: ")
                                                  + length + "\r\n\r\n"),
                  refusal("400 Bad Request", "/x", bad_request))
            << length;
    }
}

TEST_F(ServerTest, ContentLengthOutOfRangeIsPayloadTooLarge) {
    start();

    EXPECT_EQ(ask_until_closed(
                  address(), "POST /x HTTP/1.1\r\nContent-Length: 99999999999999999999999\r\n\r\n"),
              refusal("413 Payload Too Large", "/x", too_large));
}

// A body is taken up to the limit, and one past it is refused unread.
TEST_F(ServerTest, BodyPastTheLimitIsPayloadTooLarge) {
    constexpr size_t max_bytes = 4;
    Server::Limits limits;

    limits.max_body_bytes = max_bytes;
    limit(limits);
    server().register_handler("/echo", echo);
    start();

    EXPECT_EQ(ask(address(), "POST /echo HTTP/1.1\r\nContent-Length: 4\r\n\r\nabcd"),
              answer("200 OK", "/echo", "abcd"));
    EXPECT_EQ(ask_until_closed(address(), "POST /echo HTTP/1.1\r\nContent-Length: 5\r\n\r\n"),
              refusal("413 Payload Too Large", "/echo", too_large_past(max_bytes)));
}

// A handler registered with the largest body it takes is held to that, more
// or less than the limit, at its path and beneath it, and no other handler is.
TEST_F(ServerTest, HandlerTakesBodiesUpToItsOwnLimit) {
    constexpr size_t max_bytes = 4;
    constexpr size_t larger = 6;
    constexpr size_t smaller = 2;
    Server::Limits limits;

    limits.max_body_bytes = max_bytes;
    limit(limits);
    server().register_handler("/echo", echo);
    server().register_handler("/echo/large", echo, larger);
    server().register_handler("/echo/small", echo, smaller);
    start();

    const auto connection = connect_when_listening(address());

    connection->send_all("POST /echo/large HTTP/1.1\r\nContent-Length: 6\r\n\r\nabcdef");
    EXPECT_EQ(read_answer(*connection), answer("200 OK", "/echo/large", "abcdef"));
    connection->send_all("POST /echo/large/x?y HTTP/1.1\r\nContent-Length: 6\r\n\r\nabcdef");
    EXPECT_EQ(read_answer(*connection), answer("200 OK", "/echo/large/x?y", "abcdef"));
    connection->send_all("POST /echo HTTP/1.1\r\nContent-Length: 5\r\n\r\n");
    EXPECT_EQ(read_all(*connection),
              refusal("413 Payload Too Large", "/echo", too_large_past(max_bytes)));

    EXPECT_EQ(
        ask_until_closed(address(), "POST /echo/large HTTP/1.1\r\nContent-Length: 7\r\n\r\n"),
        refusal("413 Payload Too Large", "/echo/large", too_large_past(larger)));
    EXPECT_EQ(
        ask_until_closed(address(), "POST /echo/small HTTP/1.1\r\nContent-Length: 3\r\n\r\n"),
        refusal("413 Payload Too Large", "/echo/small", too_large_past(smaller)));
}

// A body sent in chunks has no length to say where the next request starts.
TEST_F(ServerTest, ChunkedBodyIsNotImplemented) {
    start();

    EXPECT_EQ(ask_until_closed(address(),
                               "POST /x HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n"),
              refusal("501 Not Implemented", "/x", not_implemented));
}

// The request line must fit in the limit on a request's line and headers.
// The server reads only as far as the limit, which is all that is sent.
TEST_F(ServerTest, RequestLinePastTheLimitIsUriTooLong) {
    constexpr size_t max_head_bytes = 32;
    Server::Limits limits;

    limits.max_head_bytes = max_head_bytes;
    limit(limits);
    start();

    EXPECT_EQ(ask_until_closed(address(), "GET /" + string(max_head_bytes - 5, 'a')),
              refusal("414 URI Too Long", "", uri_too_long));
}

// A request's line and headers are taken up to the limit, the blank line
// that ends them included, and refused past it.
TEST_F(ServerTest, HeadersPastTheLimitAreTooLarge) {
    constexpr size_t max_head_bytes = 32;
    Server::Limits limits;

    limits.max_head_bytes = max_head_bytes;
    limit(limits);
    server().register_handler("/hello", answer_with("Hello"));
    start();

    // 21 bytes of request line, 9 of header, and 2 of blank line.
    EXPECT_EQ(ask(address(), "GET /hello HTTP/1.1\r\nX-A: 12\r\n\r\n"),
              answer("200 OK", "/hello", "Hello"));
    EXPECT_EQ(ask_until_closed(address(), "GET /hello HTTP/1.1\r\nX-A: 123\r\n\r"),
              refusal("431 Request Header Fields Too Large", "/hello", headers_too_large));
}

// A connection that sends nothing for the idle limit is closed.
TEST_F(ServerTest, IdleConnectionIsClosed) {
    // The limit times the wait for the first request as well as for the
    // next, so it is long enough for a machine as slow as one running
    // ThreadSanitizer to send the request before the server stops waiting.
    constexpr auto idle = seconds(1);
    Server::Limits limits;

    limits.idle_timeout_ms = idle;
    limit(limits);
    server().register_handler("/hello", answer_with("Hello"));
    start();

    const auto connection = connect_when_listening(address());

    connection->send_all(get("/hello"));
    ASSERT_EQ(read_answer(*connection), answer("200 OK", "/hello", "Hello"));
    EXPECT_EQ(read_all(*connection), "");
}

// A client holding a connection open, halfway through a request, does not
// keep another from being answered.
TEST_F(ServerTest, ClientsAreServedAtOnce) {
    server().register_handler("/hello", answer_with("Hello"));
    start();

    const auto holding = connect_when_listening(address());

    holding->send_all(get("/hello"));
    ASSERT_EQ(read_answer(*holding), answer("200 OK", "/hello", "Hello"));
    holding->send_all("GET /hello HTTP/1.1\r\n");

    EXPECT_EQ(ask(address(), get("/hello")), answer("200 OK", "/hello", "Hello"));
}

// A client that takes every connection does not keep others out, by sending
// its headers a byte at a time.
TEST_F(ServerTest, SlowHeadersDoNotKeepOthersOut) {
    const auto limits = limits_for_holding();

    limit(limits);
    server().register_handler("/hello", answer_with("Hello"));
    start();

    const SlowSender slow(address(), limits.max_connections, "GET /hello HTTP/1.1\r\nX-A: ");

    EXPECT_EQ(ask_as_another(address()), answer("200 OK", "/hello", "Hello"));
}

// Nor by sending a body a byte at a time.
TEST_F(ServerTest, SlowBodiesDoNotKeepOthersOut) {
    const auto limits = limits_for_holding();

    limit(limits);
    server().register_handler("/hello", answer_with("Hello"));
    start();

    const SlowSender slow(address(), limits.max_connections,
                          "POST /hello HTTP/1.1\r\nContent-Length: 1000000\r\n\r\n");

    EXPECT_EQ(ask_as_another(address()), answer("200 OK", "/hello", "Hello"));
}

// Nor by never reading the answers it asks for.
TEST_F(ServerTest, AnswersNotReadDoNotKeepOthersOut) {
    // More than the system takes to send, which counts as sent.
    constexpr size_t answer_bytes = 32 * Megabyte;
    auto limits = limits_for_holding();
    vector<ISocket::Ptr> holding;

    // What the system takes earns little time.
    limits.min_bytes_per_second = answer_bytes;
    limit(limits);
    server().register_handler("/hello", answer_with("Hello"));
    server().register_handler("/large", answer_with(string(answer_bytes, 'x')));
    start();

    for (size_t index = 0; index < limits.max_connections; ++index) {
        holding.push_back(connect_when_listening(address()));
        holding.back()->send_all(get("/large"));
    }

    EXPECT_EQ(ask_as_another(address()), answer("200 OK", "/hello", "Hello"));
}

// Nor by leaving each open once it is answered.
TEST_F(ServerTest, ConnectionsLeftOpenDoNotKeepOthersOut) {
    const auto limits = limits_for_holding();
    vector<ISocket::Ptr> holding;

    limit(limits);
    server().register_handler("/hello", answer_with("Hello"));
    start();

    for (size_t index = 0; index < limits.max_connections; ++index) {
        holding.push_back(connect_when_listening(address()));
        holding.back()->send_all(get("/hello"));
        ASSERT_EQ(read_answer(*holding.back()), answer("200 OK", "/hello", "Hello"));
    }

    EXPECT_EQ(ask_as_another(address()), answer("200 OK", "/hello", "Hello"));
}

// To make room, the server closes the connection idle longest, not the one
// opened first. It takes connections in the order they are made, so once the
// third is answered, the second has waited since before either other was.
TEST_F(ServerTest, ConnectionIdleLongestIsClosedForAnother) {
    auto limits = limits_for_holding();

    limits.max_connections = 3;
    limit(limits);
    server().register_handler("/hello", answer_with("Hello"));
    start();

    const auto first = connect_when_listening(address());
    const auto second = connect_when_listening(address());
    const auto third = connect_when_listening(address());

    for (const auto* const connection : {&third, &first}) {
        (*connection)->send_all(get("/hello"));
        ASSERT_EQ(read_answer(**connection), answer("200 OK", "/hello", "Hello"));
    }

    EXPECT_EQ(ask_as_another(address()), answer("200 OK", "/hello", "Hello"));
    EXPECT_EQ(read_all(*second), "");

    first->send_all(get("/hello"));
    EXPECT_EQ(read_answer(*first), answer("200 OK", "/hello", "Hello"));
}

// An address is served no more connections at once than its limit.
TEST_F(ServerTest, ConnectionsPastTheLimitForAnAddressAreClosed) {
    const auto host = own_address();
    Server::Limits limits;

    if (!host) {
        GTEST_SKIP() << "This machine has no address but loopback";
    }

    limits.max_connections_per_address = 1;
    limit(limits, *host);
    server().register_handler("/hello", answer_with("Hello"));
    start();

    const auto first = connect_when_listening(address());

    first->send_all(get("/hello"));
    ASSERT_EQ(read_answer(*first), answer("200 OK", "/hello", "Hello"));
    EXPECT_EQ(read_all(*connect_when_listening(address())), "");

    first->send_all("GET /hello HTTP/1.1\r\nConnection: close\r\n\r\n");
    ASSERT_NE(read_all(*first), "");
    EXPECT_EQ(ask(address(), get("/hello")), answer("200 OK", "/hello", "Hello"));
}

// All that is on this machine shares its loopback address, so the limit for
// each address leaves it out.
TEST_F(ServerTest, LoopbackIsNotLimitedAsAnAddress) {
    constexpr size_t count = 5;
    Server::Limits limits;
    vector<ISocket::Ptr> open;

    limits.max_connections_per_address = 1;
    limit(limits);
    server().register_handler("/hello", answer_with("Hello"));
    start();
    open.reserve(count);

    for (size_t index = 0; index < count; ++index) {
        open.push_back(connect_when_listening(address()));
    }

    for (const auto& connection : open) {
        connection->send_all(get("/hello"));
        EXPECT_EQ(read_answer(*connection), answer("200 OK", "/hello", "Hello"));
    }
}

// A peer keeps its connection open and quiet between requests, for longer
// than the headers of one may take.
TEST_F(ServerTest, QuietConnectionIsKeptOpen) {
    constexpr auto quiet = milliseconds(1'200);

    limit(limits_for_holding());
    server().register_handler("/hello", answer_with("Hello"));
    start();

    const auto connection = connect_when_listening(address());

    sleep_for(quiet);
    connection->send_all(get("/hello"));
    ASSERT_EQ(read_answer(*connection), answer("200 OK", "/hello", "Hello"));
    sleep_for(quiet);
    connection->send_all(get("/hello"));
    EXPECT_EQ(read_answer(*connection), answer("200 OK", "/hello", "Hello"));
}

// Headers that start to come with the request before them have no longer
// than any others.
TEST_F(ServerTest, SlowHeadersAfterAnotherRequestAreGivenUp) {
    limit(limits_for_holding());
    server().register_handler("/hello", answer_with("Hello"));
    start();

    const auto connection = connect_when_listening(address());

    connection->send_all(get("/hello") + "GET /hello HTTP/1.1\r\n");
    ASSERT_EQ(read_answer(*connection), answer("200 OK", "/hello", "Hello"));
    EXPECT_EQ(read_all(*connection), "");
}

// A body may take longer than the grace, if it comes fast enough.
TEST_F(ServerTest, BodySentFastEnoughIsTaken) {
    // For twice the grace. Each piece allows ten seconds more, from the first,
    // sent with the head, so that a machine slow to run this does not fail it.
    constexpr size_t pieces = 50;
    constexpr size_t piece_bytes = 10'000;
    constexpr auto interval = milliseconds(20);
    const string piece(piece_bytes, 'x');

    limit(limits_for_holding());
    server().register_handler("/hello", answer_with("Hello"));
    start();

    const auto connection = connect_when_listening(address());

    connection->send_all("POST /hello HTTP/1.1\r\nContent-Length: "
                         + to_string(pieces * piece_bytes) + "\r\n\r\n" + piece);

    for (size_t index = 1; index < pieces; ++index) {
        sleep_for(interval);
        connection->send_all(piece);
    }

    EXPECT_EQ(read_answer(*connection), answer("200 OK", "/hello", "Hello"));
}

// The time the server takes to read a body it sends is not the client's.
TEST_F(ServerTest, SlowReaderOfAnAnswerIsNotTheClients) {
    limit(limits_for_holding());
    server().register_handler("/late", [](const Request& /*request*/, Response& /*response*/,
                                          ConnectionInfo& connection) {
        connection.send_body(make_unique<LateReader>(), 2);
    });
    start();

    EXPECT_EQ(ask(address(), get("/late")), answer("200 OK", "/late", "xx"));
}

// A client past the limit on connections is served once one closes, where
// none is idle.
TEST_F(ServerTest, ConnectionsPastTheLimitWaitForOneToClose) {
    constexpr auto waiting = milliseconds(200);
    Server::Limits limits;

    limits.max_connections = 1;
    limit(limits);
    server().register_handler("/hello", answer_with("Hello"));
    start();

    auto first = connect_when_listening(address());

    // Halfway through its next request, so that it is not idle.
    first->send_all(get("/hello") + "GET /hello HTTP/1.1\r\n");
    ASSERT_EQ(read_answer(*first), answer("200 OK", "/hello", "Hello"));

    const auto second = connect_when_listening(address());

    second->send_all(get("/hello"));
    second->set_receive_timeout(waiting);
    EXPECT_THROW((void)read_answer(*second), system_error);

    first.reset();
    second->set_receive_timeout(answer_timeout);
    EXPECT_EQ(read_answer(*second), answer("200 OK", "/hello", "Hello"));
}

// Once stopped, the server no longer listens.
TEST_F(ServerTest, StopEndsStart) {
    start();

    stop();

    EXPECT_THROW((void)ISocket::connect(address()), system_error);
}

// A server stopped before it starts never listens.
TEST_F(ServerTest, StartAfterStopReturnsAtOnce) {
    server().stop();

    server().start(backlog);

    EXPECT_THROW((void)ISocket::connect(address()), system_error);
}

// stop() ends start() from a handler, on the thread serving a connection.
TEST_F(ServerTest, StopFromAHandler) {
    server().register_handler("/stop", stopping(server()));
    start();

    // The connection is ended before the answer is sent.
    EXPECT_EQ(ask(address(), get("/stop")), "");
    join();

    EXPECT_THROW((void)ISocket::connect(address()), system_error);
}

// stop() wakes the server by connecting to it, which takes a descriptor, so
// it tries again until it has one.
TEST_F(ServerTest, StopWithoutADescriptorEndsStartOnceThereIsOne) {
    // Time for the server to wait for the next client, and for stop() to find
    // no descriptor. The test passes without it, but then may not test that.
    constexpr auto waiting = milliseconds(100);

    server().register_handler("/hello", answer_with("Hello"));

    const auto serving = async(launch::async, [this] {
        server().start(backlog);
    });

    ASSERT_EQ(ask(address(), get("/hello")), answer("200 OK", "/hello", "Hello"));
    sleep_for(waiting);

    auto none = make_unique<NoDescriptors>();
    const auto stopping = async(launch::async, [this] {
        server().stop();
    });

    sleep_for(waiting);
    none.reset();
    EXPECT_EQ(serving.wait_for(answer_timeout), future_status::ready);

    // Wakes the server if it was not, so that the test ends.
    server().stop();
    stopping.wait();
}

// Clients that hold connections open, sending nothing or halfway through a
// request, do not keep the server from stopping: their connections are
// ended.
TEST_F(ServerTest, StopWithClientsHoldingConnections) {
    // Time for the server to take the clients and wait for their requests.
    // The test passes without it, but then may not stop the server
    // mid-request.
    constexpr auto reading = milliseconds(100);

    server().register_handler("/hello", answer_with("Hello"));
    start();

    const auto idle = connect_when_listening(address());

    idle->send_all(get("/hello"));
    ASSERT_EQ(read_answer(*idle), answer("200 OK", "/hello", "Hello"));

    const auto halfway = connect_when_listening(address());

    halfway->send_all("GET /hello HTTP/1.1\r\n");
    sleep_for(reading);
    server().stop();
    join();

    EXPECT_THROW((void)ISocket::connect(address()), system_error);
    EXPECT_EQ(read_all(*idle), "");
    EXPECT_EQ(read_all(*halfway), "");
}

// A handler that throws is answered with an Internal Server Error, and the
// server goes on to answer the next request on the connection.
TEST_F(ServerTest, HandlerThatThrowsIsInternalServerError) {
    server().register_handler("/data", throw_invalid_identifier);
    server().register_handler("/hello", answer_with("Hello"));
    start();

    const auto connection = connect_when_listening(address());

    connection->send_all(get("/data/x"));
    EXPECT_EQ(read_answer(*connection),
              problem("500 Internal Server Error", "/data/x", internal_server_error));
    connection->send_all(get("/hello"));
    EXPECT_EQ(read_answer(*connection), answer("200 OK", "/hello", "Hello"));
}

// The server answers as soon as it reads the header line, so the request
// ends there, leaving nothing unread.
TEST_F(ServerTest, HeaderWithoutColonIsBadRequest) {
    server().register_handler("/hello", answer_with("Hello"));
    start();

    EXPECT_EQ(ask_until_closed(address(), "GET /hello HTTP/1.1\r\nNo colon here\r\n"),
              refusal("400 Bad Request", "/hello", bad_request));
    EXPECT_EQ(ask(address(), get("/hello")), answer("200 OK", "/hello", "Hello"));
}

// A CR within a line is refused, so that none is sent back in X-Request-Path.
TEST_F(ServerTest, CarriageReturnWithinALineIsBadRequest) {
    start();

    EXPECT_EQ(ask_until_closed(address(), "GET /a\rX-Forged: 1 HTTP/1.1\r\n"),
              refusal("400 Bad Request", "", bad_request));
    EXPECT_EQ(ask_until_closed(address(), "GET /a HTTP/1.1\r\nHost: local\rhost\r\n"),
              refusal("400 Bad Request", "/a", bad_request));
}

// A header set on every answer is carried by a handler's, in place of the one
// it gave, and by the server's own: for a path with no handler, when a
// handler throws, and to a request it refuses.
TEST_F(ServerTest, EveryAnswerCarriesTheHeaderSetOnIt) {
    server().register_handler("/hello", [](const Request& /*request*/, Response& response,
                                           ConnectionInfo& /*connection*/) {
        response.headers().set("X-Every", "the handler's");
        response.set_body("Hello");
    });
    server().register_handler("/data", throw_invalid_identifier);
    server().set_header_on_every_answer("X-Every", "the server's");
    start();

    const vector<string> answers{
        ask(address(), get("/hello")),
        ask(address(), get("/missing")),
        ask(address(), get("/data/x")),
        ask_until_closed(address(), "\r\n"),
        ask_until_closed(address(), "POST /x HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n"),
    };

    for (const auto& answered : answers) {
        EXPECT_NE(answered.find("\r\nX-Every: the server's\r\n"), string::npos) << answered;
        EXPECT_EQ(answered.find("the handler's"), string::npos) << answered;
    }
}

// A client that leaves before its answer is sent ends only its own
// connection, and the server goes on to answer the next request.
TEST_F(ServerTest, ClientThatLeavesBeforeItsAnswerDoesNotStopTheServer) {
    // More than a connection holds unsent, so sending it fails once the
    // client is gone.
    constexpr size_t large_body_bytes = 16 * Megabyte;
    promise<void> client_left;
    const auto left = client_left.get_future().share();

    server().register_handler("/large", [left](const Request& /*request*/, Response& response,
                                               ConnectionInfo& /*connection*/) {
        left.wait();
        response.set_body(string(large_body_bytes, 'x'));
    });
    server().register_handler("/hello", answer_with("Hello"));
    start();

    const auto connection = connect_when_listening(address());

    connection->send_all(get("/large"));
    connection->close();
    client_left.set_value();

    EXPECT_EQ(ask(address(), get("/hello")), answer("200 OK", "/hello", "Hello"));
}

// A handler is given the address and port the connection came from.
TEST_F(ServerTest, HandlerKnowsWhereTheConnectionCameFrom) {
    server().register_handler("/from", answer_with_remote_address);
    start();

    const auto connection = connect_when_listening(address());
    const auto from = connection->local_address().to_string();

    connection->send_all(get("/from"));
    EXPECT_EQ(read_answer(*connection), answer("200 OK", "/from", from));
}

// A handler is given the address and port of this machine the connection
// reached.
TEST_F(ServerTest, HandlerKnowsWhereTheConnectionReached) {
    server().register_handler("/to", answer_with_local_address);
    start();

    const auto connection = connect_when_listening(address());
    const auto reached = connection->remote_address().to_string();

    connection->send_all(get("/to"));
    EXPECT_EQ(read_answer(*connection), answer("200 OK", "/to", reached));
}

// A server bound to every address gives a handler the one the connection
// reached, not the one the server was bound to.
TEST_F(ServerTest, HandlerKnowsWhichOfEveryAddressTheConnectionReached) {
    bind(Address("0.0.0.0", 0));
    server().register_handler("/to", answer_with_local_address);
    start();

    const Address loopback("127.0.0.1", address().port());
    const auto connection = connect_when_listening(loopback);

    connection->send_all(get("/to"));
    EXPECT_EQ(read_answer(*connection), answer("200 OK", "/to", loopback.to_string()));
}

// Each connection counts every request it carries, the one being answered
// included, whichever handler answers it, or none.
TEST_F(ServerTest, HandlerKnowsHowManyRequestsTheConnectionCarried) {
    server().register_handler("/count", answer_with_requests);
    start();

    const auto connection = connect_when_listening(address());

    connection->send_all(get("/count") + get("/missing") + get("/count"));
    EXPECT_EQ(read_answer(*connection), answer("200 OK", "/count", "1"));
    EXPECT_EQ(read_answer(*connection), problem("404 Not Found", "/missing", not_found));
    EXPECT_EQ(read_answer(*connection), answer("200 OK", "/count", "3"));
    EXPECT_EQ(ask(address(), get("/count")), answer("200 OK", "/count", "1"));
}

// The node a handler finds the connection carries the signature of is known
// to the handlers of the requests after it on that connection, and on no
// other.
TEST_F(ServerTest, NodeTheConnectionCarriesIsKnownToItsLaterRequests) {
    server().register_handler("/sign", sign_as_node);
    server().register_handler("/node", answer_with_node);
    start();

    const auto connection = connect_when_listening(address());

    connection->send_all(get("/node") + get("/sign") + get("/node"));
    EXPECT_EQ(read_answer(*connection), answer("200 OK", "/node", "none"));
    EXPECT_EQ(read_answer(*connection), answer("200 OK", "/sign", ""));
    EXPECT_EQ(read_answer(*connection), answer("200 OK", "/node", node_id));
    EXPECT_EQ(ask(address(), get("/node")), answer("200 OK", "/node", "none"));
}

// Each request answered is logged, before its answer is sent: its method and
// target, who asked, and the answer's status and length.
TEST_F(LoggedServerTest, AnswerIsLogged) {
    server().register_handler("/hello", answer_with("Hello"));
    start();

    EXPECT_EQ(ask(address(), get("/hello?x=1")), answer("200 OK", "/hello?x=1", "Hello"));
    EXPECT_TRUE(logged({"[NFO]", "Answered GET /hello?x=1 from 127.0.0.1:", ": 200, 5 bytes"}));
}

TEST_F(LoggedServerTest, AnswerReadAsItIsSentIsLoggedWithItsLength) {
    server().register_handler("/file", answer_reading("abc", 3));
    start();

    EXPECT_EQ(ask(address(), get("/file")), answer("200 OK", "/file", "abc"));
    EXPECT_TRUE(logged({"Answered GET /file from 127.0.0.1:", ": 200, 3 bytes"}));
}

TEST_F(LoggedServerTest, AnswerToAPathWithNoHandlerIsLogged) {
    start();

    EXPECT_EQ(ask(address(), get("/missing")), problem("404 Not Found", "/missing", not_found));
    EXPECT_TRUE(logged({"Answered GET /missing from 127.0.0.1:",
                        ": 404, " + to_string(not_found.size()) + " bytes"}));
}

// The key of a bundle stored encrypted, which its path carries (HttpApi
// §12.1), is what keeps it unread.
TEST_F(LoggedServerTest, KeyInATargetIsNotLogged) {
    const string bundle = "/data/sha256/aa/AES256-CBC/";
    const string key(64, 'b');
    server().register_handler("/data", throw_invalid_identifier);
    start();

    (void)ask(address(), get(bundle + key + "/film.mp4"));

    EXPECT_TRUE(logged({"[ERR]", "Could not answer GET " + bundle + "<key>/film.mp4 from"}));
    EXPECT_TRUE(logged({"[NFO]", "Answered GET " + bundle + "<key>/film.mp4 from"}));
    EXPECT_FALSE(logged({key}));
}

// Searches are most of what a node answers, so they are logged at Debug.
TEST_F(LoggedServerTest, AnswerToASearchIsLoggedAtDebug) {
    server().register_handler("/data/search/", answer_with("{}"));
    Logger::reset_levels(Logger::Level::Debug);
    start();

    (void)ask(address(), get("/data/search/ab"));

    EXPECT_TRUE(logged({"[DBG]", "Answered GET /data/search/ab from 127.0.0.1:"}));
    EXPECT_FALSE(logged({"[NFO]", "/data/search/ab"}));
}

// The answer to a HEAD is logged with the length sent, which is none.
TEST_F(LoggedServerTest, AnswerToAHeadIsLoggedWithNoBody) {
    server().register_handler("/hello", answer_with("Hello"));
    start();

    const auto connection = connect_when_listening(address());

    connection->send_all("HEAD /hello HTTP/1.1\r\n\r\n");
    EXPECT_EQ(read_head(*connection),
              "HTTP/1.1 200 OK\r\nContent-Length: 5\r\nX-Request-Path: /hello\r\n\r\n");
    EXPECT_TRUE(logged({"Answered HEAD /hello from 127.0.0.1:", ": 200, 0 bytes"}));
}

// A request whose line cannot be read names no method or target.
TEST_F(LoggedServerTest, RefusalOfALineNotReadIsLogged) {
    start();

    EXPECT_EQ(ask_until_closed(address(), "\r\n"), refusal("400 Bad Request", "", bad_request));
    EXPECT_TRUE(logged({"Answered a request from 127.0.0.1:",
                        ": 400, " + to_string(bad_request.size()) + " bytes"}));
}

// Each of the requests on a connection is logged.
TEST_F(LoggedServerTest, EachRequestOnAConnectionIsLogged) {
    server().register_handler("/a", answer_with("a"));
    server().register_handler("/b", answer_with("bb"));
    start();

    const auto connection = connect_when_listening(address());

    connection->send_all(get("/a") + "POST /b HTTP/1.1\r\nContent-Length: 0\r\n\r\n");
    EXPECT_EQ(read_answer(*connection), answer("200 OK", "/a", "a"));
    EXPECT_EQ(read_answer(*connection), answer("200 OK", "/b", "bb"));
    EXPECT_TRUE(logged({"Answered GET /a from 127.0.0.1:", ": 200, 1 bytes"}));
    EXPECT_TRUE(logged({"Answered POST /b from 127.0.0.1:", ": 200, 2 bytes"}));
}

// A server with no descriptor for the next client says so once, however often
// it tries, and serves clients again once it has one.
TEST_F(LoggedServerTest, ServesAgainAfterRunningOutOfDescriptors) {
    // Longer than the server waits before it tries again.
    constexpr auto several_tries = milliseconds(1'500);
    // Time for the server to take the second client.
    constexpr auto taking = milliseconds(100);
    Server::Limits limits;

    // The server takes the second client, which waits for room, and then the
    // third, connected while there are descriptors, only once the first has
    // gone and there are none.
    limits.max_connections = 1;
    limit(limits);
    server().register_handler("/hello", answer_with("Hello"));
    start();

    auto first = connect_when_listening(address());

    // Halfway through its next request, so that it is not idle.
    first->send_all(get("/hello") + "GET /hello HTTP/1.1\r\n");
    ASSERT_EQ(read_answer(*first), answer("200 OK", "/hello", "Hello"));

    auto second = connect_when_listening(address());
    auto third = connect_when_listening(address());

    sleep_for(taking);

    auto none = make_unique<NoDescriptors>();

    first.reset();
    sleep_for(several_tries);
    EXPECT_EQ(times_logged({"[WRN]", "Could not accept a connection"}), 1U);

    none.reset();
    second.reset();
    third.reset();
    EXPECT_EQ(ask(address(), get("/hello")), answer("200 OK", "/hello", "Hello"));
}
