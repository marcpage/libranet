#include "PeerConnection.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <deque>
#include <exception>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>

#include "http/ApiPaths.hpp"
#include "http/HeaderNames.hpp"
#include "http/HeaderValues.hpp"
#include "http/Headers.hpp"
#include "http/Methods.hpp"
#include "http/Request.hpp"
#include "http/Response.hpp"
#include "http/ResponseCode.hpp"
#include "http/Tokens.hpp"
#include "http/Version.hpp"
#include "io/BufferedReader.hpp"
#include "io/IReader.hpp"
#include "io/MeteredReader.hpp"
#include "io/SocketReader.hpp"
#include "logger/Logger.hpp"
#include "net/Address.hpp"
#include "net/ISocket.hpp"
#include "types/Check.hpp"
#include "types/SharedSettings.hpp"

using http::connection_close_option;
using http::connection_header;
using http::content_length_header;
using http::head_method;
using http::host_header;
using http::http_version;
using http::patch_method;
using http::post_method;
using http::put_method;
using http::Request;
using http::Response;
using http::ResponseCode;
using http::search_path_prefix;
using http::Tokens;
using http::transfer_encoding_header;
using io::BufferedReader;
using io::IReader;
using io::MeteredReader;
using io::SocketReader;
using logger::Logger;
using net::Address;
using net::ISocket;
using peer::PeerConnection;
using std::all_of;
using std::byte;
using std::ceil;
using std::current_exception;
using std::deque;
using std::errc;
using std::exception;
using std::exception_ptr;
using std::function;
using std::future;
using std::invalid_argument;
using std::make_error_code;
using std::make_exception_ptr;
using std::make_unique;
using std::mutex;
using std::nullopt;
using std::optional;
using std::promise;
using std::rethrow_exception;
using std::scoped_lock;
using std::size_t;
using std::string;
using std::string_view;
using std::system_error;
using std::thread;
using std::to_string;
using std::unique_lock;
using types::Check;
using types::connect_timeout_setting;
using types::request_timeout_setting;

namespace {

using Status = ResponseCode::Status;

// limits, once checked. Throws invalid_argument, naming the setting, for a
// timeout that is not positive, as the Python node refuses one.
PeerConnection::Limits checked(const PeerConnection::Limits& limits) {
    (void)Check::positive(limits.connect_timeout_ms, connect_timeout_setting);
    (void)Check::positive(limits.request_timeout_ms, request_timeout_setting);
    return limits;
}

// Whether target is a path, and perhaps a query, of visible characters
// (RFC 9112 §3.2.1).
bool is_origin_form(string_view target) {
    return !target.empty() && '/' == target.front()
           && all_of(target.begin(), target.end(), [](char character) {
        return '!' <= character && character <= '~';
    });
}

// Whether a request with the method has a body, even an empty one, whose
// length is given (RFC 9110 §8.6).
bool has_body(string_view method) {
    return post_method == method || put_method == method || patch_method == method;
}

// The request as text to send: as HTTP/1.1, with Host naming the node at
// address, and the length of its body, where it has one or its method
// expects one. Throws invalid_argument for a request whose answer could
// not be told from the next one's.
string framed(Request request, const Address& address) {
    auto& headers = request.headers();
    const auto method = request.method();

    if (!Tokens::is_token(method) || !is_origin_form(request.uri())) {
        throw invalid_argument("Not a request line: " + request.request_line());
    }

    if (head_method == method) {
        throw invalid_argument("The answer to a HEAD gives a length it does not send");
    }

    if (headers.has(transfer_encoding_header)) {
        throw invalid_argument("A request is not sent with a Transfer-Encoding");
    }

    headers.set(host_header, address.to_string());
    headers.remove(content_length_header);

    if (!request.body().empty() || has_body(method)) {
        headers.set(content_length_header, to_string(request.body().size()));
    }

    if (!headers.is_safe_to_write()) {
        throw invalid_argument("A header of the request is not a line of its own");
    }

    request.set_version(http_version);
    return request.to_string();
}

// The next final answer, past the interim (1xx) ones before it (RFC 9110
// §15.2), or nothing once the connection ends. Throws invalid_argument for
// a switch to another protocol, which nothing asked for, and what
// Response::read() throws.
optional<Response> read_final(MeteredReader& reader, const Response::Limits& limits) {
    auto answer = Response::read(reader, limits);

    while (answer && answer->code().is_informational()) {
        if (Status::SwitchingProtocols == answer->code()) {
            throw invalid_argument("The node switched protocols, which nothing asked for");
        }

        answer = Response::read(reader, limits);
    }

    return answer;
}

// Whether a socket's call failed only as its timeout passed. EAGAIN and
// EWOULDBLOCK are the same error on Linux and macOS.
bool is_timeout(const system_error& error) {
    return errc::resource_unavailable_try_again == error.code();
}

// What failure says went wrong.
string reason(const exception_ptr& failure) {
    string what;

    try {
        rethrow_exception(failure);
    } catch (const exception& error) {
        what = error.what();
    }

    return what;
}

// Reads with a function, as a connection reads with a method of its own.
class FunctionReader final : public IReader {
public:
    using Read = function<optional<size_t>(byte* data, size_t size)>;

    explicit FunctionReader(Read read)
        : m_read(std::move(read)) {}

    [[nodiscard]] optional<size_t> read_some(byte* data, size_t size) override {
        return m_read(data, size);
    }

private:
    Read m_read;
};

// Ends the connection on socket both ways, so that a thread sending or
// reading it stops.
void end_connection(ISocket& socket) noexcept {
    try {
        socket.shutdown();
    } catch (const exception& error) {
        // The node may have ended it already.
        lDebug << "Could not end a connection to a peer:" << error.what();
    }
}

// Gives a request its answer, and calls answered, if any.
void give(promise<Response>& answer, const PeerConnection::Answered& answered,
          Response response) {
    answer.set_value(std::move(response));

    if (answered) {
        answered();
    }
}

// Gives a request failure in place of its answer, and calls answered, if any.
void fail(promise<Response>& answer, const PeerConnection::Answered& answered,
          const exception_ptr& failure) {
    answer.set_exception(failure);

    if (answered) {
        answered();
    }
}

} // namespace

namespace peer {

PeerConnection::PeerConnection(Address address, const Limits& limits)
    : m_address(std::move(address))
    , m_limits(checked(limits))
    , m_socket(ISocket::connect(m_address, m_limits.connect_timeout_ms)) {
    // A request takes no longer to send than its answer may take to come.
    m_socket->set_send_timeout(m_limits.request_timeout_ms);
    m_sender = thread([this] {
        _send_all();
    });

    try {
        m_reader = thread([this] {
            _read_all();
        });
    } catch (const system_error&) {
        close();
        throw;
    }
}

PeerConnection::~PeerConnection() {
    // Threads that cannot be joined would outlive this object, so then
    // nothing is safe but to end the program, as their destructors would.
    try {
        close();
    } catch (const exception& error) {
        lFatal << "Could not close a connection to a peer:" << error.what();
    }
}

size_t PeerConnection::slowest_in_time(const Limits& limits) {
    const std::chrono::duration<double> time = limits.request_timeout_ms;

    return static_cast<size_t>(
        ceil(static_cast<double>(limits.answer.max_body_bytes) / time.count()));
}

future<Response> PeerConnection::send(Request request, Answered answered,
                                      Receiving receiving) {
    auto request_line = request.request_line();
    const auto is_search = request.path_after(search_path_prefix).has_value();
    auto text = framed(std::move(request), m_address);
    promise<Response> answer;
    auto promised = answer.get_future();

    {
        const scoped_lock lock(m_mutex);

        if (m_closed) {
            throw Closed("The connection to " + m_address.to_string() + " is closed");
        }

        // The node has the request timeout from now to take it.
        if (m_pending_requests.empty()) {
            m_oldest_due_since = Clock::now();
        }

        m_pending_requests.push_back({
            std::move(request_line),
            is_search,
            std::move(answer),
            std::move(answered),
            std::move(receiving),
        });
        m_unsent_requests.push_back(std::move(text));
    }

    m_send_ready.notify_one();
    return promised;
}

const Address& PeerConnection::address() const noexcept {
    return m_address;
}

bool PeerConnection::is_open() const {
    const scoped_lock lock(m_mutex);

    return !m_closed;
}

bool PeerConnection::was_turned_away() const {
    const scoped_lock lock(m_mutex);

    return m_turned_away;
}

void PeerConnection::close() {
    const scoped_lock joining(m_join_mutex);

    _close_for(make_exception_ptr(
        Closed("The connection to " + m_address.to_string() + " was closed")));
    end_connection(*m_socket);

    if (m_sender.joinable()) {
        m_sender.join();
    }

    if (m_reader.joinable()) {
        m_reader.join();
    }
}

// Sends each request queued, in turn, until the connection closes. A send
// that fails closes it; the reader still reads the answers the node sent to
// what was sent before, until the node closes it too, or one takes too long.
void PeerConnection::_send_all() {
    try {
        while (const auto text = _next_to_send()) {
            m_socket->send_all(*text);
            _note_sent();
        }
    } catch (const exception& error) {
        lDebug << "Could not send to" << m_address.to_string() + ":" << error.what();
        _close_for(current_exception());
    }
}

// The next request to send, once one is queued, or nothing once the
// connection has closed.
optional<string> PeerConnection::_next_to_send() {
    unique_lock<mutex> lock(m_mutex);

    m_send_ready.wait(lock, [this] {
        return m_closed || !m_unsent_requests.empty();
    });

    if (m_closed) {
        return nullopt;
    }

    auto text = std::move(m_unsent_requests.front());

    m_unsent_requests.pop_front();
    return text;
}

// Reads the answers, giving each to its request, until the connection is
// to close; then closes it, and fails the requests still waiting.
void PeerConnection::_read_all() {
    try {
        auto receiver = make_unique<FunctionReader>([this](byte* data, size_t size) {
            return _receive(data, size);
        });
        // One reader for the connection, whose buffer keeps what was sent
        // after one answer, as the next, for the next read.
        MeteredReader reader(make_unique<BufferedReader>(std::move(receiver)),
                             m_limits.answer.max_head_bytes);

        while (_read_answer(reader)) {
        }

        _close_for(make_exception_ptr(Closed(m_address.to_string() + " closed the connection")));
    } catch (const exception& error) {
        lDebug << "Could not read from" << m_address.to_string() + ":" << error.what();
        _close_for(current_exception());
    }

    end_connection(*m_socket);
    _fail_pending();
}

// Reads the next answer, and gives it to the oldest request waiting.
// Returns false once the connection is to close: the node closed it, or
// said it would. Throws invalid_argument for an answer nothing asked for,
// and what read_final() throws.
bool PeerConnection::_read_answer(MeteredReader& reader) {
    auto answer = read_final(reader, m_limits.answer);

    if (!answer) {
        return false;
    }

    auto waiting = _take_oldest_pending();
    const auto closing = answer->headers().has_option(connection_header, connection_close_option);

    lAt(waiting.is_search ? Logger::Level::Debug : Logger::Level::Info)
        << m_address.to_string() << "answered" << waiting.request_line + ":"
        << to_string(answer->status_code()) + "," << answer->body().size() << "bytes";

    // Closed before the answer is given, so that its request sees it so.
    if (closing) {
        // A signature refused, as when either clock is wrong, says nothing of
        // whether the node would keep this one (HandshakeProtocol §5.3).
        const auto turned_away = Status::Unauthorized != answer->code();

        _close_for(make_exception_ptr(
                       Closed(m_address.to_string()
                              + (turned_away ? " turned this node away"
                                             : " refused this node's signature"))),
                   turned_away);
    }

    give(waiting.answer, waiting.answered, std::move(*answer));
    return !closing;
}

// Reads what the node sends next into data, up to size bytes, or nothing
// once it has closed the connection. While no request waits, it waits as
// long as the node sends nothing; while one does, it throws system_error
// once the oldest has waited the request timeout for its whole answer.
optional<size_t> PeerConnection::_receive(byte* data, size_t size) {
    SocketReader socket(*m_socket);

    while (true) {
        m_socket->set_receive_timeout(_time_left());

        try {
            const auto read = socket.read_some(data, size);

            _note_received(read.value_or(0));
            return read;
        } catch (const system_error& error) {
            if (!is_timeout(error)) {
                throw;
            }

            lDebug << "Still waiting to read from" << m_address.to_string() + ":" << error.what();
        }
    }
}

// How long to wait for the node to send something: until the oldest
// request waiting times out, or, while none waits, as long as that would
// take, after which it waits again. Throws system_error once one has timed
// out.
PeerConnection::Milliseconds PeerConnection::_time_left() const {
    const scoped_lock lock(m_mutex);

    if (m_pending_requests.empty()) {
        return m_limits.request_timeout_ms;
    }

    const auto waited_ms = std::chrono::floor<Milliseconds>(Clock::now() - m_oldest_due_since);
    const auto left_ms = m_limits.request_timeout_ms - waited_ms;

    if (left_ms.count() <= 0) {
        throw system_error(make_error_code(errc::timed_out),
                           m_address.to_string() + " did not answer in full within "
                               + to_string(m_limits.request_timeout_ms.count()) + " ms");
    }

    return left_ms;
}

// Says that bytes of the answer to the oldest request waiting came.
void PeerConnection::_note_received(size_t bytes) const {
    Receiving receiving;

    {
        const scoped_lock lock(m_mutex);

        if (0 == bytes || m_pending_requests.empty()) {
            return;
        }

        receiving = m_pending_requests.front().receiving;
    }

    if (receiving) {
        receiving(bytes);
    }
}

// Notes that the node took a request. Its answer is due from now if no other
// is waited for; otherwise the oldest gets no more time.
void PeerConnection::_note_sent() {
    const scoped_lock lock(m_mutex);

    if (m_pending_requests.size() == m_unsent_requests.size() + 1) {
        m_oldest_due_since = Clock::now();
    }
}

// The oldest request waiting, now answered, so that the answer to the next is
// due from now. Throws invalid_argument where none waits, for
// an answer nothing asked for.
PeerConnection::PendingRequest PeerConnection::_take_oldest_pending() {
    const scoped_lock lock(m_mutex);

    if (m_pending_requests.empty()) {
        throw invalid_argument(m_address.to_string() + " sent an answer nothing asked for");
    }

    auto oldest = std::move(m_pending_requests.front());

    m_pending_requests.pop_front();
    m_oldest_due_since = Clock::now();
    return oldest;
}

// Closes the connection for failure, unless it has closed already: no
// request is taken or sent after it, and those waiting fail once the reader
// has stopped. turned_away says the node closed it after answering, but not
// for a signature it refused.
void PeerConnection::_close_for(const exception_ptr& failure, bool turned_away) {
    {
        const scoped_lock lock(m_mutex);

        m_turned_away = m_turned_away || turned_away;

        if (m_closed) {
            return;
        }

        m_closed = true;
        m_failure = failure;
    }

    m_send_ready.notify_all();
}

// Fails every request still waiting, once the reader has stopped, logging
// each: the oldest with what closed the connection, and the others with
// Closed, saying so.
void PeerConnection::_fail_pending() {
    deque<PendingRequest> waiting;
    exception_ptr failure;

    {
        const scoped_lock lock(m_mutex);

        waiting.swap(m_pending_requests);
        m_unsent_requests.clear();
        failure = m_failure;
    }

    if (waiting.empty()) {
        return;
    }

    const auto why = reason(failure);
    const auto because =
        "The connection to " + m_address.to_string() + " closed before the answer came: " + why;

    for (const auto& request : waiting) {
        lInfo << m_address.to_string() << "did not answer" << request.request_line + ":" << why;
    }

    fail(waiting.front().answer, waiting.front().answered, failure);
    waiting.pop_front();

    for (auto& request : waiting) {
        fail(request.answer, request.answered, make_exception_ptr(Closed(because)));
    }
}

} // namespace peer
