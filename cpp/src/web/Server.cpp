#include "Server.hpp"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <exception>
#include <iterator>
#include <list>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include "ConnectionInfo.hpp"
#include "PacedSocket.hpp"
#include "bundle/PartPath.hpp"
#include "http/ApiPaths.hpp"
#include "http/HeaderNames.hpp"
#include "http/HeaderValues.hpp"
#include "http/Headers.hpp"
#include "http/Methods.hpp"
#include "http/Problem.hpp"
#include "http/Request.hpp"
#include "http/Response.hpp"
#include "http/ResponseCode.hpp"
#include "http/Url.hpp"
#include "io/BufferedReader.hpp"
#include "io/IReader.hpp"
#include "io/MeteredReader.hpp"
#include "logger/Logger.hpp"
#include "net/Address.hpp"
#include "net/ISocket.hpp"
#include "net/IpAddress.hpp"
#include "types/Check.hpp"
#include "types/Constants.hpp"
#include "types/Converter.hpp"

using bundle::PartPath;
using http::connection_close_option;
using http::connection_header;
using http::content_length_header;
using http::head_method;
using http::Problem;
using http::Request;
using http::request_path_header;
using http::Response;
using http::ResponseCode;
using http::search_path_prefix;
using http::Url;
using io::BufferedReader;
using io::IReader;
using io::MeteredReader;
using logger::Logger;
using net::Address;
using net::IpAddress;
using net::ISocket;
using std::count_if;
using std::errc;
using std::error_code;
using std::exception;
using std::list;
using std::make_unique;
using std::min;
using std::mutex;
using std::nullopt;
using std::optional;
using std::pair;
using std::runtime_error;
using std::scoped_lock;
using std::size_t;
using std::string;
using std::string_view;
using std::system_error;
using std::thread;
using std::to_string;
using std::unique_lock;
using std::unordered_map;
using std::vector;
using std::chrono::seconds;
using std::chrono::steady_clock;
using types::Check;
using types::Converter;
using types::read_chunk_size;
using web::ConnectionInfo;
using web::PacedSocket;
using web::Server;

namespace {

using Handlers = unordered_map<string, Server::Registered>;
using Reason = Request::Refused::Reason;
using Status = ResponseCode::Status;
// Header names, each with its value.
using HeaderValues = vector<pair<string, string>>;
// A body read as it is sent, or nothing for the response's own.
using ReadBody = optional<ConnectionInfo::Body>;

void file_not_found(const Request& /*request*/, Response& response,
                    ConnectionInfo& /*connection*/) {
    Problem::answer_not_found(response);
}

// A request read from a connection, and why it is refused, if it is. A
// refused request is answered with the problem, without a handler, and its
// connection closed.
struct Received {
    Request request;
    bool line_read{false}; // Whether the request line was read, naming the request
    optional<Problem> refusal;
};

// Why a request whose line, headers, or length are not HTTP is refused.
Problem unreadable() {
    return {Status::BadRequest, "The request could not be read."};
}

// Why a request whose body is larger than max_bytes is refused (HttpApi
// §17.2).
Problem too_large(size_t max_bytes) {
    // Mistaken: the problem keeps its own copy of the detail, not a view of
    // the temporary. cppcheck loses Problem's constructors in a file that
    // names it with `using http::Problem;` (see Problem.hpp).
    // cppcheck-suppress returnDanglingLifetime
    return {Problem::Type::ContentTooLarge, Status::PayloadTooLarge,
            "The request's body is larger than " + to_string(max_bytes)
                + " bytes, the most the server takes."};
}

// Why a request that Request::read() refused for reason is, by a server that
// takes a body of max_bytes.
Problem problem_of(Reason reason, size_t max_bytes) {
    switch (reason) {
        case Reason::LineTooLong:
            return {Status::UriTooLong, "The request line is longer than the server reads."};
        case Reason::HeadersTooLong:
            return {Status::RequestHeaderFieldsTooLarge,
                    "The request's headers are longer than the server reads."};
        case Reason::BodyTooLarge:
            return too_large(max_bytes);
        case Reason::TransferEncoded:
            return {Status::NotImplemented,
                    "A body sent with a Transfer-Encoding cannot be read."};
        case Reason::Unreadable:
            break;
    }

    return unreadable();
}

// The handler in handlers, by path, that has uri: the one at uri itself, or
// else the one at the longest path uri is under; file_not_found, taking a body
// of max_body_bytes, when none has it.
Server::Registered handler_for(const Handlers& handlers, string_view uri, size_t max_body_bytes) {
    const string uri_text(uri);
    const auto found_handler = handlers.find(uri_text);

    if (found_handler != handlers.end()) {
        return found_handler->second;
    }

    const auto path = uri.substr(0, uri.find('?'));
    string best_prefix;
    Server::Registered best_handler{file_not_found, max_body_bytes};

    for (const auto& [prefix, registered] : handlers) {
        if (Url::is_at_or_beneath(path, prefix) && prefix.size() > best_prefix.size()) {
            best_prefix = prefix;
            best_handler = registered;
        }
    }

    return best_handler;
}

// The next request on the connection, which reader reads from client, with no
// larger a body than its handler in handlers takes, or nothing if the
// connection ended before it was all sent, as a client's does once it is done.
optional<Received> read_request(MeteredReader& reader, PacedSocket& client,
                                const Server::Limits& limits, const Handlers& handlers) {
    auto max_body_bytes = limits.max_body_bytes;

    try {
        auto request = Request::read(reader, {limits.max_head_bytes, limits.max_body_bytes},
                                     [&](const Request& head) {
            max_body_bytes =
                handler_for(handlers, head.uri(), limits.max_body_bytes).max_body_bytes;
            client.start_body();
            return max_body_bytes;
        });

        if (!request) {
            return nullopt;
        }

        return Received{std::move(*request), true, nullopt};
    } catch (const Request::Refused& refused) {
        lDebug << "Refused a request:" << refused.what();
        return Received{
            refused.request(),
            !refused.request().method().empty(),
            problem_of(refused.reason(), max_body_bytes),
        };
    }
}

// Whether the connection is closed once the request is answered with the
// response (RFC 9112 §9.3): when either says Connection: close, when the
// request is HTTP/1.0, which closes by default, when it was refused, and when
// its handler had the connection closed.
bool closes(const Received& received, const Response& response, const ConnectionInfo& connection) {
    return received.refusal.has_value() || connection.is_closing()
           || received.request.headers().has_option(connection_header, connection_close_option)
           || response.headers().has_option(connection_header, connection_close_option)
           || "HTTP/1.0" == received.request.version();
}

// The length of the body to send: read_body's, or else the response's own.
size_t body_size(const Response& response, const ReadBody& read_body) {
    return read_body.has_value() ? read_body->length : response.body().size();
}

// Readies the response to be sent: naming its request, giving the length of
// its body, or of read_body in its place, saying whether the connection
// closes, and dropping both when none is sent. The answer to a HEAD gives the
// length its handler's body has, as a GET's would.
void make_ready(Response& response, ReadBody& read_body, const Received& received, bool closing) {
    auto& headers = response.headers();

    if (received.line_read) {
        headers.set(request_path_header, received.request.uri());
    }

    if (closing) {
        headers.set(connection_header, connection_close_option);
    }

    if (response.code().is_bodiless()) {
        headers.remove(content_length_header);
        response.set_body("");
        read_body.reset();
        return;
    }

    if (read_body.has_value()) {
        response.set_body("");
    }

    headers.set(content_length_header, to_string(body_size(response, read_body)));

    if (head_method == received.request.method()) {
        response.set_body("");
        read_body.reset();
    }
}

// Logs the answer, ready to send, to the request received on connection: its
// method and target, where its line was read, who asked, and the answer's
// status and length. Searches, most of what is asked, are logged at Debug.
void log_answer(const Received& received, const Response& response, const ReadBody& read_body,
                const ConnectionInfo& connection) {
    const auto from = connection.remote_address().to_string() + ":";
    const auto status = to_string(response.status_code()) + ",";
    const auto bytes = body_size(response, read_body);

    if (received.line_read) {
        const auto is_search = received.request.path_after(search_path_prefix).has_value();

        lAt(is_search ? Logger::Level::Debug : Logger::Level::Info)
            << "Answered" << received.request.method()
            << PartPath::without_keys(received.request.uri()) << "from" << from << status
            << bytes << "bytes";
    } else {
        lInfo << "Answered a request from" << from << status << bytes << "bytes";
    }
}

// How long to wait, at most, for a connection to close before trying again
// what failed for want of a descriptor.
constexpr auto longest_rest = seconds(1);

// Whether accept() may work later, having failed with error: there was no
// descriptor or memory for the client, or it had gone. Any other error is the
// listener's own.
bool is_temporary(const error_code& error) {
    return errc::too_many_files_open == error || errc::too_many_files_open_in_system == error
           || errc::no_buffer_space == error || errc::not_enough_memory == error
           || errc::connection_aborted == error;
}

// Where to connect to the listener, to wake a thread waiting in accept():
// the loopback address, for a listener bound to every address.
Address wake_address(const ISocket::Ptr& listener) {
    if (!listener) {
        throw runtime_error("Failed to bind socket on the given address");
    }

    auto bound = listener->local_address();

    if ("0.0.0.0" == bound.host()) {
        return {Address::ipv4_loopback, bound.port()};
    }

    if (Address::every_address == bound.host()) {
        return {Address::ipv6_loopback, bound.port()};
    }

    return bound;
}

// Whether connecting to address, which wakes a thread waiting in accept()
// there, worked.
bool try_to_wake(const Address& address) {
    try {
        (void)ISocket::connect(address);
        return true;
    } catch (const exception& error) {
        lDebug << "Could not wake the server so that it stops:" << error.what();
        return false;
    }
}

// A handler that throws is answered with an Internal Server Error, in place of
// any body it gave, and logged, and the server goes on to the next request.
void respond(const Server::RequestHandler& handler, const Request& request, Response& response,
             ConnectionInfo& connection) {
    try {
        handler(request, response, connection);
    } catch (const exception& error) {
        lErr << "Could not answer" << request.method() << PartPath::without_keys(request.uri())
             << "from" << connection.remote_address().to_string() + ":" << error.what();
        response = Response();
        (void)connection.take_body();
        Problem(ResponseCode::Status::InternalServerError, "The request could not be answered.")
            .answer(response);
    }
}

// Ends the connection, so that the thread serving it stops reading or
// writing it. A client that has gone has ended it already.
void end(ISocket& client) noexcept {
    try {
        client.shutdown();
    } catch (const exception& error) {
        lDebug << "Could not end a connection:" << error.what();
    }
}

Server::Limits checked(const Server::Limits& limits) {
    (void)Check::positive(limits.max_connections, "The most connections a server takes");
    (void)Check::positive(limits.max_connections_per_address,
                          "The most connections a server takes from an address");
    (void)Check::positive(limits.head_timeout_ms, "The time a server gives a request's headers");
    (void)Check::positive(limits.min_bytes_per_second, "The slowest a server lets a client be");
    (void)Check::positive(limits.slow_grace_ms, "The time a server lets a client be slower");
    return limits;
}

PacedSocket::Limits pace_of(const Server::Limits& limits) {
    PacedSocket::Limits pace;

    pace.idle_timeout_ms = limits.idle_timeout_ms;
    pace.head_timeout_ms = limits.head_timeout_ms;
    pace.min_bytes_per_second = limits.min_bytes_per_second;
    pace.slow_grace_ms = limits.slow_grace_ms;
    return pace;
}

// What names the clients at address whose connections are limited together, or
// nothing for loopback: every node, browser, and proxy on this machine shares
// it.
optional<string> network_of(const Address& address) {
    const auto& host = address.host();
    // Without the zone of a link-local address, as in fe80::1%eth0.
    const auto ip_address = IpAddress::try_parse(host.substr(0, host.find('%')));

    if (!ip_address) {
        return host;
    }

    if (ip_address->is_loopback()) {
        return nullopt;
    }

    return ip_address->network().to_string();
}

// The next piece of a body read as it is sent, of at most size bytes, or
// nothing if the reader ends or throws, which is logged.
string next_piece(IReader& reader, size_t size) {
    Converter::Bytes piece(size);

    try {
        piece.resize(reader.read_some(piece.data(), size).value_or(0));
    } catch (const exception& error) {
        lWarn << "Could not read the body of an answer:" << error.what();
        return {};
    }

    return Converter::text_of(piece);
}

// Sends the client the body, as it reads it. Returns whether it sent it all:
// the reader may fail first.
bool send_body(PacedSocket& client, const ConnectionInfo::Body& body) {
    size_t sent = 0;

    while (sent < body.length) {
        const auto piece = next_piece(*body.reader, min(read_chunk_size, body.length - sent));

        if (piece.empty()) {
            lWarn << "Ended an answer after" << sent << "of the" << body.length
                  << "bytes of its body";
            return false;
        }

        client.send_all(piece);
        sent += piece.size();
    }

    return true;
}

// Reads the next request on the connection, from the reader, within limits,
// and answers it with the handler in handlers that has it, carrying each of
// every_answer. Returns whether the connection stays open for another.
bool answer_next(const Server::Limits& limits, const Handlers& handlers,
                 const HeaderValues& every_answer, PacedSocket& client, MeteredReader& reader,
                 ConnectionInfo& connection) {
    const auto received = read_request(reader, client, limits, handlers);

    if (!received.has_value()) {
        return false;
    }

    connection.count_request();

    Response response;

    if (received->refusal.has_value()) {
        received->refusal->answer(response);
    } else {
        const auto registered =
            handler_for(handlers, received->request.uri(), limits.max_body_bytes);

        respond(registered.handler, received->request, response, connection);
    }

    for (const auto& [name, value] : every_answer) {
        response.headers().set(name, value);
    }

    const auto closing = closes(*received, response, connection);
    auto read_body = connection.take_body();

    make_ready(response, read_body, *received, closing);
    log_answer(*received, response, read_body, connection);
    client.start_answer();
    client.send_all(response.to_string());

    // A body cut short leaves the client waiting for the rest, so the
    // connection closes (HttpApi §13.2).
    if (read_body.has_value() && !send_body(client, *read_body)) {
        return false;
    }

    return !closing;
}

} // namespace

namespace web {

Server::Server(Address address)
    : Server(std::move(address), Limits{}) {}

Server::Server(Address address, const Limits& limits)
    : m_address(std::move(address))
    , m_limits(checked(limits))
    , m_listener(ISocket::bind(m_address))
    , m_wake_address(wake_address(m_listener)) {}

void Server::register_handler(string_view path, RequestHandler handler,
                              optional<size_t> max_body_bytes) {
    m_handlers.insert_or_assign(
        string(path),
        Registered{std::move(handler), max_body_bytes.value_or(m_limits.max_body_bytes)});
}

void Server::set_header_on_every_answer(string name, string value) {
    m_every_answer_headers.emplace_back(std::move(name), std::move(value));
}

Address Server::local_address() const {
    return m_listener->local_address();
}

void Server::start(int backlog) {
    if (!_listen(backlog)) {
        return;
    }

    try {
        while (_join_closed()) {
            try {
                auto client = m_listener->accept();

                m_resting = false;
                _serve(std::move(client));
            } catch (const system_error& error) {
                if (!is_temporary(error.code())) {
                    throw;
                }

                _rest_after(error);
            }
        }
    } catch (const exception&) {
        _end_all();
        throw;
    }

    _end_all();
}

void Server::stop() {
    {
        const scoped_lock lock(m_mutex);

        m_running = false;

        for (const auto& connection : m_connections) {
            if (connection.socket) {
                end(*connection.socket);
            }
        }

        m_changed.notify_all();
    }

    _wake();
}

// Listens, unless stop() has been called. stop() wakes accept() only once
// the listener listens, so the two are ordered by m_mutex.
bool Server::_listen(int backlog) {
    const scoped_lock lock(m_mutex);

    if (!m_running) {
        m_listener->close();
        return false;
    }

    m_listener->listen(backlog);
    m_listening = true;
    return true;
}

size_t Server::_open_connections() const {
    const auto open = count_if(m_connections.begin(), m_connections.end(),
                               [](const Client& connection) {
        return nullptr != connection.socket;
    });

    return static_cast<size_t>(open);
}

size_t Server::_connections_from(const string& network) const {
    const auto open = count_if(m_connections.begin(), m_connections.end(),
                               [&network](const Client& connection) {
        return nullptr != connection.socket && network == connection.network;
    });

    return static_cast<size_t>(open);
}

// The connection that has waited longest for its next request, or null where
// none waits.
Server::Client* Server::_longest_idle() {
    Client* longest = nullptr;
    auto since = steady_clock::time_point::max();

    for (auto& connection : m_connections) {
        const auto& idle_since = connection.idle_since;

        if (idle_since && *idle_since < since) {
            longest = &connection;
            since = *idle_since;
        }
    }

    return longest;
}

// Waits until fewer connections are served than the limit, ending the one
// idle longest, or the first to be idle where none is. Returns false once
// stop() has been called.
bool Server::_make_room(unique_lock<mutex>& lock) {
    const auto has_room = [this] {
        return !m_running || _open_connections() < m_limits.max_connections;
    };

    while (!has_room()) {
        auto* const idle = _longest_idle();

        if (nullptr == idle) {
            m_changed.wait(lock, [this, &has_room] {
                return has_room() || nullptr != _longest_idle();
            });
            continue;
        }

        idle->ended = true;
        idle->idle_since.reset();
        end(*idle->socket);
        // Its thread, which only waits to read, closes it at once.
        m_changed.wait(lock, has_room);
    }

    return m_running;
}

// Joins the threads of the connections that have closed. Returns false once
// stop() has been called.
bool Server::_join_closed() {
    list<Client> closed;
    bool running = false;

    {
        const scoped_lock lock(m_mutex);

        running = m_running;

        for (auto connection = m_connections.begin(); connection != m_connections.end();) {
            const auto next = std::next(connection);

            if (!connection->socket) {
                closed.splice(closed.end(), m_connections, connection);
            }

            connection = next;
        }
    }

    for (auto& connection : closed) {
        connection.thread.join();
    }

    return running;
}

// Waits, after accept() failed with error, until a connection closes, which
// frees its descriptor, or stop() is called, for longest_rest at most: Linux
// keeps the client waiting, so accept() would fail again at once. Logs only
// the first failure since a client was accepted.
void Server::_rest_after(const system_error& error) {
    if (!m_resting) {
        lWarn << "Could not accept a connection, and will try again:" << error.what();
        m_resting = true;
    }

    unique_lock<mutex> lock(m_mutex);

    // _join_closed() removed those that had closed before accept().
    (void)m_changed.wait_for(lock, longest_rest, [this] {
        return !m_running || _open_connections() < m_connections.size();
    });
}

// Wakes accept(), once stop() has been called, by connecting to it: it
// returns the connection, and start() then sees that it is to stop.
// Connecting takes a descriptor, and there may be none, so it is tried again
// as connections close, until start() no longer listens.
void Server::_wake() {
    unique_lock<mutex> lock(m_mutex);

    while (m_listening) {
        const auto open = _open_connections();

        lock.unlock();

        if (try_to_wake(m_wake_address)) {
            return;
        }

        lock.lock();
        (void)m_changed.wait_for(lock, longest_rest, [this, open] {
            return !m_listening || _open_connections() < open;
        });
    }
}

// Serves the client on a thread of its own, once there is room for it, unless
// stop() has been called, its address has as many connections as it may, or
// it cannot be served, which closes its connection.
void Server::_serve(ISocket::Ptr client) {
    if (!client || !client->is_open()) {
        return;
    }

    optional<string> network;

    try {
        network = network_of(client->remote_address());
    } catch (const exception& error) {
        // The client may have gone already.
        lDebug << "Not serving a connection whose address cannot be read:" << error.what();
        return;
    }

    unique_lock<mutex> lock(m_mutex);

    if (network && _connections_from(*network) >= m_limits.max_connections_per_address) {
        lDebug << "Not serving another connection from" << *network;
        return;
    }

    if (!_make_room(lock)) {
        return;
    }

    auto& connection = m_connections.emplace_back();

    connection.socket = std::move(client);
    connection.network = std::move(network);
    connection.idle_since = steady_clock::now();

    try {
        connection.thread = thread([this, &connection] {
            _answer_requests(connection);
        });
    } catch (const system_error& error) {
        // No thread is left to serve it, which ends only this connection.
        lWarn << "Could not start a thread to serve a connection:" << error.what();
        m_connections.pop_back();
    }
}

// Answers the requests on the client's connection, one at a time in the
// order they came, until it is to close, and then closes it.
void Server::_answer_requests(Client& client) {
    try {
        // Only this thread changes client.socket, so it reads it unguarded.
        auto& socket = *client.socket;
        ConnectionInfo connection(socket.remote_address(), socket.local_address());
        // One reader for the connection, whose buffer keeps what was sent
        // after one request, as the next, for the next read. Each reader owns
        // the one before it.
        auto owned_paced = make_unique<PacedSocket>(socket, pace_of(m_limits));
        auto& paced = *owned_paced;
        auto owned_buffered = make_unique<BufferedReader>(std::move(owned_paced));
        const auto& buffered = *owned_buffered;
        MeteredReader reader(std::move(owned_buffered), m_limits.max_head_bytes);
        auto is_open = true;

        while (m_running && is_open) {
            if (buffered.buffered_bytes() > 0) {
                paced.start_head();
            } else {
                _set_idle(client);
                paced.await_request([this, &client] {
                    _set_busy(client);
                });
            }

            is_open = answer_next(m_limits, m_handlers, m_every_answer_headers, paced, reader,
                                  connection);
        }
        // The client may go, send nothing for too long, or its connection
        // fail. Only that connection ends; the server goes on.
    } catch (const exception& error) {
        lDebug << "Stopped serving a connection:" << error.what();
    }

    const scoped_lock lock(m_mutex);

    client.socket.reset();
    client.idle_since.reset();
    m_changed.notify_all();
}

// Notes that the client's connection waits for a request, so that it may be
// ended to make room for another. One that has waited since it was accepted
// has done so for longer than its thread has run.
void Server::_set_idle(Client& client) {
    const scoped_lock lock(m_mutex);

    if (!client.ended && !client.idle_since) {
        client.idle_since = steady_clock::now();
        m_changed.notify_all();
    }
}

// Notes that a request has started to come on the client's connection. Throws
// runtime_error where the connection was ended first, so that the request is
// not acted on without an answer.
void Server::_set_busy(Client& client) {
    const scoped_lock lock(m_mutex);

    if (client.ended) {
        throw runtime_error("It was closed to make room for another");
    }

    client.idle_since.reset();
}

// Stops listening, once start() is to return, and ends every connection,
// waiting for the threads serving them.
void Server::_end_all() {
    list<Client> connections;

    {
        const scoped_lock lock(m_mutex);

        m_listening = false;
        m_changed.notify_all();

        for (const auto& connection : m_connections) {
            if (connection.socket) {
                end(*connection.socket);
            }
        }

        connections.splice(connections.end(), m_connections);
    }

    for (auto& connection : connections) {
        connection.thread.join();
    }

    m_listener->close();
}

} // namespace web
