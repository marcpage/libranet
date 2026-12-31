#include <gtest/gtest.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <exception>
#include <functional>
#include <future>
#include <initializer_list>
#include <iterator>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include "http/Request.hpp"
#include "http/Response.hpp"
#include "http/ResponseCode.hpp"
#include "io/IReader.hpp"
#include "io/MeteredReader.hpp"
#include "io/SocketReader.hpp"
#include "logger/ILogOutput.hpp"
#include "logger/Logger.hpp"
#include "net/Address.hpp"
#include "net/ISocket.hpp"
#include "peer/PeerConnection.hpp"
#include "peer/tests/Fixtures.hpp"

using fixtures::length_line;
using fixtures::read_request;
using http::Request;
using http::Response;
using http::ResponseCode;
using io::IReader;
using io::LimitExceeded;
using io::SocketReader;
using logger::ILogOutput;
using logger::Logger;
using net::Address;
using net::ISocket;
using peer::PeerConnection;
using std::all_of;
using std::any_of;
using std::atomic;
using std::back_inserter;
using std::errc;
using std::error_code;
using std::exception;
using std::function;
using std::future;
using std::future_status;
using std::generate_n;
using std::initializer_list;
using std::invalid_argument;
using std::make_error_code;
using std::make_shared;
using std::make_unique;
using std::mutex;
using std::promise;
using std::runtime_error;
using std::scoped_lock;
using std::shared_future;
using std::shared_ptr;
using std::size_t;
using std::string;
using std::string_view;
using std::system_error;
using std::thread;
using std::to_string;
using std::unique_ptr;
using std::vector;
using std::chrono::seconds;
using std::chrono::steady_clock;
using std::this_thread::sleep_for;
using testing::Test;
using std::chrono_literals::operator""ms;

namespace {

// How long to wait, at most, for what a test waits on, so that a test fails
// rather than waits forever when it does not come; and how long between
// looks.
constexpr auto patience = seconds(10);
constexpr auto look_interval = 5ms;

// A request timeout short enough for a test to wait out.
constexpr auto short_timeout = 100ms;

// The body of an answer that, sent a byte at a time with look_interval
// between, takes many times short_timeout.
constexpr size_t trickled_bytes = 400;

// An answer of 200 OK with the body, and the headers, each ended with a
// CRLF.
string ok(const string& body, const string& headers = "") {
    return "HTTP/1.1 200 OK\r\n" + headers + string(length_line)
           + to_string(body.size()) + "\r\n\r\n" + body;
}

// Waits until the connection closes.
void wait_for_end(ISocket& socket) {
    SocketReader reader(socket);

    while (reader.read_line(IReader::EolAction::MustHaveEol)) {
    }
}

// A node on the loopback address that takes one connection, and plays its
// part on the connection on a thread of its own. The connection closes once
// it has played it.
class StandInNode {
public:
    using Part = function<void(ISocket& connection)>;

    explicit StandInNode(Part part);
    ~StandInNode();

    [[nodiscard]] Address address() const;

    StandInNode(const StandInNode&) = delete;
    StandInNode& operator=(const StandInNode&) = delete;
    StandInNode(StandInNode&&) = delete;
    StandInNode& operator=(StandInNode&&) = delete;

private:
    ISocket::Ptr m_listener;
    thread m_thread;
};

StandInNode::StandInNode(Part part)
    : m_listener(ISocket::bind(Address("127.0.0.1", 0))) {
    m_listener->listen(1);
    m_thread = thread([this, part = std::move(part)] {
        try {
            const auto connection = m_listener->accept();

            connection->set_receive_timeout(patience);
            part(*connection);
        } catch (const exception& error) {
            ADD_FAILURE() << "The node failed to play its part: " << error.what();
        }
    });
}

StandInNode::~StandInNode() {
    m_thread.join();
}

Address StandInNode::address() const {
    return m_listener->local_address();
}

// The node's part: it reads count requests, and only then answers each, in
// turn, with its text as the body; then it waits for this node to close
// the connection.
StandInNode::Part reads_then_echoes(size_t count) {
    return [count](ISocket& connection) {
        vector<string> requests;

        generate_n(back_inserter(requests), count, [&connection] {
            return read_request(connection).value_or("");
        });

        for (const auto& request : requests) {
            connection.send_all(ok(request));
        }

        wait_for_end(connection);
    };
}

// The node's part: it reads count requests, and closes the connection
// without answering.
StandInNode::Part reads_then_closes(size_t count) {
    return [count](ISocket& connection) {
        for (size_t index = 0; index < count; ++index) {
            (void)read_request(connection);
        }
    };
}

// The node's part: it reads count requests, sends what it is given, and
// waits for this node to close the connection.
StandInNode::Part reads_then_sends(size_t count, string answers) {
    return [count, answers = std::move(answers)](ISocket& connection) {
        for (size_t index = 0; index < count; ++index) {
            (void)read_request(connection);
        }

        connection.send_all(answers);
        wait_for_end(connection);
    };
}

// The node's part: it reads two requests, sends the first answer, and once
// taken is set, the second; then it waits for this node to close the
// connection.
StandInNode::Part reads_two_then_sends(string first, string second, shared_future<void> taken) {
    return [first = std::move(first), second = std::move(second),
            taken = std::move(taken)](ISocket& connection) {
        (void)read_request(connection);
        (void)read_request(connection);
        connection.send_all(first);
        EXPECT_EQ(taken.wait_for(patience), future_status::ready);
        connection.send_all(second);
        wait_for_end(connection);
    };
}

// The node's part: it reads a request, and sends the answer a byte at a time,
// with a pause after each, until it is all sent or this node closes the
// connection.
StandInNode::Part reads_then_trickles(string answer) {
    return [answer = std::move(answer)](ISocket& connection) {
        (void)read_request(connection);

        try {
            for (const auto character : answer) {
                connection.send_all(string(1, character));
                sleep_for(look_interval);
            }
            // This node closed the connection, as it should.
            // NOLINTNEXTLINE(bugprone-empty-catch)
        } catch (const system_error&) {
        }
    };
}

// The node's part: it reads count requests, and answers each after a pause.
StandInNode::Part reads_then_answers_each_after(size_t count,
                                                PeerConnection::Milliseconds pause) {
    return [count, pause](ISocket& connection) {
        for (size_t index = 0; index < count; ++index) {
            (void)read_request(connection);
        }

        for (size_t index = 0; index < count; ++index) {
            sleep_for(pause);
            connection.send_all(ok("done"));
        }

        wait_for_end(connection);
    };
}

// A request with the method, target, and body.
Request request(const string& method, const string& target,
                const string& body = "") {
    Request made;

    made.set_method(method);
    made.set_uri(target);
    made.set_body(body);
    return made;
}

// The answer to come, once it has come. Throws, failing the test, if it
// takes longer than a test waits, and what it fails with if it fails.
Response answer_of(future<Response>& answer) {
    if (future_status::ready != answer.wait_for(patience)) {
        throw runtime_error("No answer came");
    }

    return answer.get();
}

// Whether the answer to come fails as it took too long.
bool times_out(future<Response>& answer) {
    try {
        (void)answer_of(answer);
    } catch (const system_error& error) {
        return errc::timed_out == error.code();
    }

    return false;
}

// Whether the connection closes before a test gives up on it.
bool closes(const PeerConnection& connection) {
    const auto deadline = steady_clock::now() + patience;

    while (connection.is_open() && steady_clock::now() < deadline) {
        sleep_for(look_interval);
    }

    return !connection.is_open();
}

// Whether the connection turns the request down as one it cannot send.
bool refused(PeerConnection& connection, Request turned_down) {
    try {
        (void)connection.send(std::move(turned_down));
    } catch (const invalid_argument&) {
        return true;
    }

    return false;
}

// Limits with a request timeout of timeout.
PeerConnection::Limits waiting(PeerConnection::Milliseconds timeout) {
    PeerConnection::Limits limits;

    limits.request_timeout_ms = timeout;
    return limits;
}

// The lines the log writes, from any thread.
struct KeptLines {
    mutex lock;
    vector<string> lines;
};

// Keeps each line it is given, behind a lock, as a connection logs from
// threads of its own.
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

// Each test keeps what is logged at Info and above.
class LoggedPeerConnectionTest : public Test {
protected:
    void SetUp() override {
        Logger::remove_all_outputs();
        Logger::add_output(make_unique<LockedOutput>(m_kept));
        Logger::reset_levels(Logger::Level::Info);
    }

    void TearDown() override {
        Logger::remove_all_outputs();
    }

    // Whether a line logged has each of texts.
    [[nodiscard]] bool logged(initializer_list<string> texts) const {
        const scoped_lock guard(m_kept->lock);

        return any_of(m_kept->lines.begin(), m_kept->lines.end(),
                      [texts](const string& line) {
            return all_of(texts.begin(), texts.end(), [&line](const string& text) {
                return string::npos != line.find(text);
            });
        });
    }

private:
    shared_ptr<KeptLines> m_kept = make_shared<KeptLines>();
};

} // namespace

// The node reads all three requests before it answers any, so they were
// sent without waiting for answers, and each answer goes to its request.
TEST(PeerConnectionTest, RequestsAreSentWithoutWaitingAndAnsweredInTurn) {
    const StandInNode node(reads_then_echoes(3));
    PeerConnection connection(node.address(), {});

    auto first = connection.send(request("GET", "/first"));
    auto second = connection.send(request("GET", "/second"));
    auto third = connection.send(request("GET", "/third"));

    EXPECT_EQ(answer_of(first).body().substr(0, 15), "GET /first HTTP");
    EXPECT_EQ(answer_of(second).body().substr(0, 16), "GET /second HTTP");
    EXPECT_EQ(answer_of(third).body().substr(0, 15), "GET /third HTTP");
    EXPECT_TRUE(connection.is_open());
    EXPECT_FALSE(connection.was_turned_away());
}

// Each request names the node in Host, and gives the length of a body, or
// of none where its method expects one.
// The node sends the second answer only once the first has been taken, so that
// no read has some of both.
TEST(PeerConnectionTest, SaysHowMuchOfTheNextAnswerDueHasCome) {
    promise<void> taken;
    const auto first_text = ok("first");
    const auto second_text = ok("the second");
    atomic<size_t> first_bytes{0};
    atomic<size_t> second_bytes{0};
    const StandInNode node(
        reads_two_then_sends(first_text, second_text, taken.get_future().share()));
    PeerConnection connection(node.address(), {});
    auto first = connection.send(request("GET", "/first"), nullptr,
                                 [&first_bytes](size_t bytes) { first_bytes += bytes; });
    auto second = connection.send(request("GET", "/second"), nullptr,
                                  [&second_bytes](size_t bytes) { second_bytes += bytes; });

    EXPECT_EQ(answer_of(first).body(), "first");
    EXPECT_EQ(first_bytes, first_text.size());
    EXPECT_EQ(second_bytes, 0U);

    taken.set_value();

    EXPECT_EQ(answer_of(second).body(), "the second");
    EXPECT_EQ(first_bytes, first_text.size());
    EXPECT_EQ(second_bytes, second_text.size());
}

TEST(PeerConnectionTest, SlowestInTimeBringsTheLargestAnswerWithinTheTimeout) {
    constexpr size_t largest = 1'001;
    constexpr size_t slowest = 101;
    constexpr auto timeout = seconds(10);
    PeerConnection::Limits limits;

    limits.answer.max_body_bytes = largest;
    limits.request_timeout_ms = timeout;

    EXPECT_EQ(PeerConnection::slowest_in_time(limits), slowest);
}

TEST(PeerConnectionTest, RequestsAreFramed) {
    const StandInNode node(reads_then_echoes(3));
    PeerConnection connection(node.address(), {});
    const auto host = "Host: " + node.address().to_string() + "\r\n";
    auto get = request("GET", "/data?x=1");

    get.headers().set("Content-Length", "9");
    get.headers().set("Host", "elsewhere");

    auto got = connection.send(get);
    auto put = connection.send(request("PUT", "/data/a", "hello"));
    auto posted = connection.send(request("POST", "/data/nodes"));

    EXPECT_EQ(answer_of(got).body(), "GET /data?x=1 HTTP/1.1\r\n" + host + "\r\n");
    EXPECT_EQ(answer_of(put).body(),
              "PUT /data/a HTTP/1.1\r\nContent-Length: 5\r\n" + host + "\r\nhello");
    EXPECT_EQ(answer_of(posted).body(),
              "POST /data/nodes HTTP/1.1\r\nContent-Length: 0\r\n" + host + "\r\n");
}

// The answer saying Connection: close is given to its request, and the
// request after it fails, as it will never be answered.
TEST(PeerConnectionTest, ConnectionCloseTurnsThisNodeAway) {
    const StandInNode node(reads_then_sends(2, ok("bye", "Connection: close\r\n")));
    PeerConnection connection(node.address(), {});

    auto answered = connection.send(request("GET", "/first"));
    auto unanswered = connection.send(request("GET", "/second"));

    EXPECT_EQ(answer_of(answered).body(), "bye");
    EXPECT_TRUE(connection.was_turned_away());
    EXPECT_FALSE(connection.is_open());
    EXPECT_THROW((void)answer_of(unanswered), PeerConnection::Closed);
    EXPECT_THROW((void)connection.send(request("GET", "/third")), PeerConnection::Closed);
}

// A node that refuses this node's signature closes the connection, as it must
// (HandshakeProtocol §5.3), but does not turn this node away.
TEST(PeerConnectionTest, RefusedSignatureDoesNotTurnThisNodeAway) {
    const StandInNode node(reads_then_sends(1, "HTTP/1.1 401 Unauthorized\r\n"
                                               "Connection: close\r\n"
                                               "Content-Length: 0\r\n\r\n"));
    PeerConnection connection(node.address(), {});

    auto answered = connection.send(request("GET", "/first"));

    EXPECT_EQ(answer_of(answered).code(), ResponseCode::Status::Unauthorized);
    EXPECT_FALSE(connection.was_turned_away());
    EXPECT_FALSE(connection.is_open());
}

// A node that closes the connection without answering does not turn this
// node away; every request waiting fails.
TEST(PeerConnectionTest, ClosingWithoutAnsweringFailsEveryRequest) {
    const StandInNode node(reads_then_closes(2));
    PeerConnection connection(node.address(), {});

    auto first = connection.send(request("GET", "/first"));
    auto second = connection.send(request("GET", "/second"));

    EXPECT_THROW((void)answer_of(first), PeerConnection::Closed);
    EXPECT_THROW((void)answer_of(second), PeerConnection::Closed);
    EXPECT_FALSE(connection.was_turned_away());
    EXPECT_FALSE(connection.is_open());
}

// The oldest request fails with why the answer could not be read, and the
// others with the connection closing.
TEST(PeerConnectionTest, UnreadableAnswerFailsEveryRequest) {
    const StandInNode node(reads_then_sends(2, "NOT HTTP\r\n\r\n"));
    PeerConnection connection(node.address(), {});

    auto first = connection.send(request("GET", "/first"));
    auto second = connection.send(request("GET", "/second"));

    EXPECT_THROW((void)answer_of(first), invalid_argument);
    EXPECT_THROW((void)answer_of(second), PeerConnection::Closed);
    EXPECT_FALSE(connection.is_open());
}

TEST(PeerConnectionTest, AnswerTooLargeFails) {
    const StandInNode node(reads_then_sends(1, ok("hello")));
    auto limits = waiting(PeerConnection::default_request_timeout_ms);

    limits.answer.max_body_bytes = 4;

    PeerConnection connection(node.address(), limits);
    auto answer = connection.send(request("GET", "/large"));

    EXPECT_THROW((void)answer_of(answer), LimitExceeded);
}

TEST(PeerConnectionTest, AnswerNothingAskedForCloses) {
    const StandInNode node(reads_then_sends(0, ok("unasked")));
    PeerConnection connection(node.address(), {});

    EXPECT_TRUE(closes(connection));
    EXPECT_THROW((void)connection.send(request("GET", "/late")), PeerConnection::Closed);
}

// Interim answers come before the final one (RFC 9110 §15.2).
TEST(PeerConnectionTest, InterimAnswersAreSkipped) {
    const StandInNode node(reads_then_sends(1, "HTTP/1.1 100 Continue\r\n\r\n" + ok("done")));
    PeerConnection connection(node.address(), {});

    auto answer = connection.send(request("GET", "/data"));

    EXPECT_EQ(answer_of(answer).body(), "done");
    EXPECT_TRUE(connection.is_open());
}

TEST(PeerConnectionTest, NoAnswerWithinTheRequestTimeoutFails) {
    const StandInNode node(reads_then_sends(1, ""));
    PeerConnection connection(node.address(), waiting(short_timeout));
    auto answer = connection.send(request("GET", "/slow"));

    try {
        (void)answer_of(answer);
        ADD_FAILURE() << "An answer came";
    } catch (const system_error& error) {
        EXPECT_EQ(error.code(), make_error_code(errc::timed_out));
    }

    EXPECT_FALSE(connection.is_open());
}

// The request timeout is for the whole answer, so a node cannot hold a request
// by sending a little at a time.
TEST(PeerConnectionTest, TrickledAnswerFailsOnceTheRequestTimeoutPasses) {
    const StandInNode node(reads_then_trickles(ok(string(trickled_bytes, 'x'))));
    PeerConnection connection(node.address(), waiting(short_timeout));
    auto answer = connection.send(request("GET", "/trickled"));

    EXPECT_TRUE(times_out(answer));
    EXPECT_FALSE(connection.is_open());
}

// Sending more requests gives the oldest no more time.
TEST(PeerConnectionTest, LaterRequestsDoNotExtendATrickledAnswer) {
    const StandInNode node(reads_then_trickles(ok(string(trickled_bytes, 'x'))));
    PeerConnection connection(node.address(), waiting(short_timeout));
    auto oldest = connection.send(request("GET", "/trickled"));

    try {
        vector<future<Response>> later;

        while (future_status::ready != oldest.wait_for(look_interval)) {
            later.push_back(connection.send(request("GET", "/later")));
        }
        // The connection closed between a look and a send.
        // NOLINTNEXTLINE(bugprone-empty-catch)
    } catch (const PeerConnection::Closed&) {
    }

    EXPECT_TRUE(times_out(oldest));
}

// Each answer has the request timeout from when the one before it came, so
// that requests sent together may take longer than it in all.
TEST(PeerConnectionTest, EachAnswerHasTheRequestTimeout) {
    constexpr auto pause = 300ms;
    constexpr auto timeout = pause * 2;
    const StandInNode node(reads_then_answers_each_after(3, pause));
    PeerConnection connection(node.address(), waiting(timeout));

    auto first = connection.send(request("GET", "/first"));
    auto second = connection.send(request("GET", "/second"));
    auto third = connection.send(request("GET", "/third"));

    EXPECT_EQ(answer_of(first).body(), "done");
    EXPECT_EQ(answer_of(second).body(), "done");
    EXPECT_EQ(answer_of(third).body(), "done");
}

// The request timeout counts only while a request waits: a connection with
// none waiting stays open past it.
TEST(PeerConnectionTest, IdleConnectionStaysOpen) {
    constexpr auto idle = short_timeout * 3;
    const StandInNode node(reads_then_echoes(1));
    PeerConnection connection(node.address(), waiting(short_timeout));

    sleep_for(idle);

    ASSERT_TRUE(connection.is_open());

    auto answer = connection.send(request("GET", "/later"));

    EXPECT_EQ(answer_of(answer).body().substr(0, 15), "GET /later HTTP");
}

TEST(PeerConnectionTest, CloseFailsWaitingRequests) {
    const StandInNode node(reads_then_sends(1, ""));
    PeerConnection connection(node.address(), {});
    auto answer = connection.send(request("GET", "/never"));

    connection.close();

    EXPECT_FALSE(connection.is_open());
    EXPECT_FALSE(connection.was_turned_away());
    EXPECT_THROW((void)answer_of(answer), PeerConnection::Closed);
    EXPECT_THROW((void)connection.send(request("GET", "/after")), PeerConnection::Closed);
    EXPECT_NO_THROW(connection.close());
}

// Requests whose answers could not be told from the next one's.
TEST(PeerConnectionTest, RequestsThatCannotBeFramedAreRefused) {
    const StandInNode node(wait_for_end);
    PeerConnection connection(node.address(), {});
    auto chunked = request("POST", "/data/nodes", "body");
    auto broken = request("GET", "/data");
    auto unnamed = request("GET", "/data");

    chunked.headers().set("Transfer-Encoding", "chunked");
    broken.headers().set("X-Split", "one\r\nX-Other: two");
    unnamed.headers().set("", "nameless");

    EXPECT_TRUE(refused(connection, request("HEAD", "/data")));
    EXPECT_TRUE(refused(connection, request("G T", "/data")));
    EXPECT_TRUE(refused(connection, request("GET", "data")));
    EXPECT_TRUE(refused(connection, request("GET", "/da ta")));
    EXPECT_TRUE(refused(connection, chunked));
    EXPECT_TRUE(refused(connection, broken));
    EXPECT_TRUE(refused(connection, unnamed));
    EXPECT_TRUE(connection.is_open());
}

TEST(PeerConnectionTest, TimeoutsMustBePositive) {
    const Address nowhere("127.0.0.1", 1);
    PeerConnection::Limits no_connect;
    PeerConnection::Limits no_request;

    no_connect.connect_timeout_ms = 0ms;
    no_request.request_timeout_ms = -1ms;

    EXPECT_THROW((void)PeerConnection(nowhere, no_connect), invalid_argument);
    EXPECT_THROW((void)PeerConnection(nowhere, no_request), invalid_argument);
}

// A listener that takes no connection holds as many as its queue has room
// for, and the next waits to be taken, until the connect timeout passes.
// Its backlog is 1: macOS takes 0 for the most it allows.
TEST(PeerConnectionTest, ConnectTimesOut) {
    constexpr auto most_tries = 16;
    const auto listener = ISocket::bind(Address("127.0.0.1", 0));
    PeerConnection::Limits limits;
    vector<unique_ptr<PeerConnection>> held;
    error_code failure;

    limits.connect_timeout_ms = short_timeout;
    listener->listen(1);

    for (auto tries = 0; tries < most_tries && !failure; ++tries) {
        try {
            held.push_back(make_unique<PeerConnection>(listener->local_address(), limits));
        } catch (const system_error& error) {
            failure = error.code();
        }
    }

    // Some systems, such as macOS 27, answer a connect past the full queue
    // at once and then reset it, so none waits to time out.
    if (failure != errc::timed_out) {
        GTEST_SKIP() << "A connect past the full queue was answered, not left to time out: "
                     << failure.message();
    }
}

// Each request answered is logged, before its answer is given: the node, the
// request's method and target, and the answer's status and length.
TEST_F(LoggedPeerConnectionTest, AnswerIsLogged) {
    const StandInNode node(reads_then_echoes(2));
    PeerConnection connection(node.address(), {});
    const auto where = node.address().to_string();

    auto got = connection.send(request("GET", "/data?x=1"));
    auto put = connection.send(request("PUT", "/data/a", "hello"));
    const auto got_bytes = to_string(answer_of(got).body().size());
    const auto put_bytes = to_string(answer_of(put).body().size());

    EXPECT_TRUE(logged({"[NFO]", where + " answered GET /data?x=1: 200, " + got_bytes + " bytes"}));
    EXPECT_TRUE(logged({where + " answered PUT /data/a: 200, " + put_bytes + " bytes"}));
}

// Searches are most of what a node asks, so their answers are logged at Debug.
TEST_F(LoggedPeerConnectionTest, AnswerToASearchIsLoggedAtDebug) {
    Logger::reset_levels(Logger::Level::Debug);
    const StandInNode node(reads_then_echoes(1));
    PeerConnection connection(node.address(), {});
    const auto where = node.address().to_string();

    auto found = connection.send(request("GET", "/data/search/ab"));
    (void)answer_of(found);

    EXPECT_TRUE(logged({"[DBG]", where + " answered GET /data/search/ab: 200, "}));
    EXPECT_FALSE(logged({"[NFO]", "/data/search/ab"}));
}

// Each request waiting when the connection closes is logged, with why, before
// it fails.
TEST_F(LoggedPeerConnectionTest, RequestsNotAnsweredAreLogged) {
    const StandInNode node(reads_then_closes(2));
    PeerConnection connection(node.address(), {});
    const auto where = node.address().to_string();

    auto first = connection.send(request("GET", "/first"));
    auto second = connection.send(request("POST", "/second"));

    EXPECT_THROW((void)answer_of(first), PeerConnection::Closed);
    EXPECT_THROW((void)answer_of(second), PeerConnection::Closed);
    EXPECT_TRUE(
        logged({where + " did not answer GET /first: " + where + " closed the connection"}));
    EXPECT_TRUE(
        logged({where + " did not answer POST /second: " + where + " closed the connection"}));
}

TEST_F(LoggedPeerConnectionTest, RequestsWaitingOnCloseAreLogged) {
    const StandInNode node(reads_then_sends(1, ""));
    PeerConnection connection(node.address(), {});
    const auto where = node.address().to_string();
    auto answer = connection.send(request("GET", "/never"));

    connection.close();

    EXPECT_THROW((void)answer_of(answer), PeerConnection::Closed);
    EXPECT_TRUE(logged({where + " did not answer GET /never: The connection to " + where
                        + " was closed"}));
}
