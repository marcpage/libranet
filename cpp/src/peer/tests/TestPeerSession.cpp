#include <gtest/gtest.h>
#include <chrono>
#include <cstddef>
#include <exception>
#include <functional>
#include <future>
#include <memory>
#include <optional>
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
#include "identity/MessageSigner.hpp"
#include "identity/MessageVerifier.hpp"
#include "identity/NodeIdentity.hpp"
#include "net/Address.hpp"
#include "net/ISocket.hpp"
#include "peer/PeerConnection.hpp"
#include "peer/PeerSession.hpp"
#include "peer/tests/Fixtures.hpp"
#include "storage/HashPrefix.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"
#include "storage/tests/Fixtures.hpp"

using fixtures::MemorySource;
using fixtures::parsed;
using fixtures::read_request;
using fixtures::ScratchDirectory;
using fixtures::verifier_of;
using http::Request;
using http::Response;
using http::ResponseCode;
using identity::MessageSigner;
using identity::NodeIdentity;
using net::Address;
using net::ISocket;
using peer::PeerConnection;
using peer::PeerSession;
using std::exception;
using std::function;
using std::future_status;
using std::invalid_argument;
using std::make_shared;
using std::make_unique;
using std::promise;
using std::shared_ptr;
using std::size_t;
using std::string;
using std::system_error;
using std::thread;
using std::to_string;
using std::vector;
using std::chrono::seconds;
using storage::HashPrefix;
using storage::IDataSource;
using storage::Identifier;
using testing::Test;

namespace {

// How long a node waits, at most, for this node to send something, so that
// a test fails rather than waits forever when it does not come.
constexpr auto patience = seconds(10);

// How a node answers a request, given as sent: with the text this gives.
using Answering = function<string(const string& request)>;

// A node on the loopback address that takes one connection, and answers each
// request on it in turn, on a thread of its own, until the connection
// closes.
class StandInNode {
public:
    explicit StandInNode(Answering answering);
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

StandInNode::StandInNode(Answering answering)
    : m_listener(ISocket::bind(Address("127.0.0.1", 0))) {
    m_listener->listen(1);
    m_thread = thread([this, answering = std::move(answering)] {
        try {
            const auto connection = m_listener->accept();

            connection->set_receive_timeout(patience);

            while (const auto request = read_request(*connection)) {
                connection->send_all(answering(*request));
            }
            // This node may end the connection while answers are on their way,
            // as a session does once one fails its check.
            // NOLINTNEXTLINE(bugprone-empty-catch)
        } catch (const system_error&) {
        } catch (const exception& error) {
            ADD_FAILURE() << "The node failed to answer: " << error.what();
        }
    });
}

StandInNode::~StandInNode() {
    m_thread.join();
}

Address StandInNode::address() const {
    return m_listener->local_address();
}

// An answer of 200 OK with the body, and its length.
Response ok(string body) {
    Response answer;

    answer.set_status_code(ResponseCode::Status::Ok);
    answer.headers().set("Content-Length", to_string(body.size()));
    answer.set_body(std::move(body));
    return answer;
}

// Answers each request with its text, as the body of an answer signer signs.
Answering signed_echo(const MessageSigner& signer) {
    return [signer](const string& request) {
        auto answer = ok(request);

        signer.sign(answer);
        return answer.to_string();
    };
}

// Answers each request with its text, unsigned.
string unsigned_echo(const string& request) {
    return ok(request).to_string();
}

// Answers each request with what cannot be read as an answer.
string unreadable(const string& request) {
    return "not an answer to " + request;
}

// Answers each request with a body other than the one signer signed.
Answering changed_after_signing(const MessageSigner& signer) {
    return [signer](const string& /*request*/) {
        auto answer = ok("hello");

        signer.sign(answer);
        answer.set_body("jello");
        return answer.to_string();
    };
}

// Answers each request with an answer signer signs, saying Connection:
// close.
Answering turning_away(const MessageSigner& signer) {
    return [signer](const string& request) {
        auto answer = ok(request);

        answer.headers().set("Connection", "close");
        signer.sign(answer);
        return answer.to_string();
    };
}

// Answers each request with how many it has answered, this one counted, in
// an answer signer signs.
Answering counting(const MessageSigner& signer) {
    return [signer, answered = 0](const string& /*request*/) mutable {
        auto answer = ok(to_string(++answered));

        signer.sign(answer);
        return answer.to_string();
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

// The id of a node whose hash begins with digits, with zeros after them.
Identifier id_of(string digits) {
    constexpr size_t hash_digits = 64;

    digits.resize(hash_digits, '0');
    return {"sha256", std::move(digits)};
}

// Each test has this node, the peer it has a session with, and another
// node, each with a key of its own, and a store that holds their public
// keys.
class PeerSessionTest : public Test {
protected:
    PeerSessionTest()
        : m_store(make_shared<MemorySource>())
        , m_this_node(m_directory.path() / "this-node.pem", *m_store)
        , m_peer(m_directory.path() / "peer.pem", *m_store)
        , m_other(m_directory.path() / "other.pem", *m_store) {}

    // A session with the peer at address, whose answers are checked against
    // the keys keys holds.
    [[nodiscard]] PeerSession session_checking(const Address& address,
                                               const IDataSource::Ptr& keys) const {
        return {make_unique<PeerConnection>(address, PeerConnection::Limits{}), m_peer.id(),
                MessageSigner(m_this_node), verifier_of(keys)};
    }

    // A session with the peer at address, which holds the peer's key.
    [[nodiscard]] PeerSession session_with(const Address& address) const {
        return session_checking(address, m_store);
    }

    // A session with the node node_id at address, held as the sessions a
    // node ranks are.
    [[nodiscard]] shared_ptr<PeerSession> shared_session(const Address& address,
                                                         const Identifier& node_id) const {
        return make_shared<PeerSession>(
            make_unique<PeerConnection>(address, PeerConnection::Limits{}), node_id,
            MessageSigner(m_this_node), verifier_of(m_store));
    }

    [[nodiscard]] const Identifier& peer_id() const {
        return m_peer.id();
    }

    [[nodiscard]] const Identifier& other_id() const {
        return m_other.id();
    }

    [[nodiscard]] MessageSigner peer_signer() const {
        return MessageSigner(m_peer);
    }

    [[nodiscard]] MessageSigner other_signer() const {
        return MessageSigner(m_other);
    }

    // Whether the request echoed as answer's body was signed by this node,
    // with its key.
    [[nodiscard]] bool echoes_this_nodes(const Response& answer) const {
        const auto echoed = parsed(string(answer.body()));
        const auto signer = verifier_of(m_store).verify(echoed);

        return signer && signer->verified
               && signer->node_id == m_this_node.id();
    }

private:
    ScratchDirectory m_directory;
    shared_ptr<MemorySource> m_store;
    NodeIdentity m_this_node;
    NodeIdentity m_peer;
    NodeIdentity m_other;
};

} // namespace

// The peer echoes each request, so each answer shows its request was signed
// as this node, and was given to its request.
TEST_F(PeerSessionTest, RequestsAreSignedAndAnswersGiven) {
    const StandInNode peer(signed_echo(peer_signer()));
    auto session = session_with(peer.address());

    const auto answers = session.exchange(
        {request("GET", "/data/seek"), request("POST", "/data/nodes", R"({"nodes": {}})")});

    ASSERT_EQ(answers.size(), 2U);
    EXPECT_EQ(answers.at(0).body().substr(0, 19), "GET /data/seek HTTP");
    EXPECT_EQ(answers.at(1).body().substr(0, 21), "POST /data/nodes HTTP");
    EXPECT_TRUE(echoes_this_nodes(answers.at(0)));
    EXPECT_TRUE(echoes_this_nodes(answers.at(1)));
    EXPECT_TRUE(session.is_open());
    EXPECT_FALSE(session.was_turned_away());
}

TEST_F(PeerSessionTest, TryAskGivesTheAnswerOrNothingOnceTheSessionEnds) {
    const StandInNode peer(signed_echo(peer_signer()));
    const StandInNode stranger(unsigned_echo);
    auto session = session_with(peer.address());
    auto ended = session_with(stranger.address());

    const auto answer = session.try_ask(request("GET", "/data/seek"));

    EXPECT_EQ(answer.value_or(Response()).body().substr(0, 19), "GET /data/seek HTTP");
    EXPECT_FALSE(ended.try_ask(request("GET", "/data/seek")).has_value());
    EXPECT_FALSE(ended.is_open());
    EXPECT_FALSE(ended.try_ask(request("GET", "/data/seek")).has_value());
}

// NOLINTBEGIN(bugprone-unchecked-optional-access)

TEST_F(PeerSessionTest, TrySendSaysWhenTheAnswerHasCome) {
    promise<void> came;
    const StandInNode peer(signed_echo(peer_signer()));
    auto session = session_with(peer.address());
    auto asked = session.try_send(request("GET", "/data/seek"), [&came] { came.set_value(); });

    ASSERT_TRUE(asked.has_value());
    EXPECT_EQ(came.get_future().wait_for(patience), future_status::ready);
    EXPECT_EQ(asked->answer.wait_for(seconds(0)), future_status::ready);

    const auto answer = session.try_receive(std::move(*asked));

    EXPECT_EQ(answer.value_or(Response()).body().substr(0, 19), "GET /data/seek HTTP");
}

// The node never answers, and closing the session fails the request.
TEST_F(PeerSessionTest, TrySendSaysWhenNoAnswerWillCome) {
    promise<void> came;
    const StandInNode peer([](const string&) { return string(); });
    auto session = session_with(peer.address());
    auto asked = session.try_send(request("GET", "/data/seek"), [&came] { came.set_value(); });

    ASSERT_TRUE(asked.has_value());
    session.close();

    EXPECT_EQ(came.get_future().wait_for(patience), future_status::ready);
    EXPECT_FALSE(session.try_receive(std::move(*asked)).has_value());
    EXPECT_FALSE(session.try_send(request("GET", "/data/seek")).has_value());
}

// NOLINTEND(bugprone-unchecked-optional-access)

TEST_F(PeerSessionTest, UnsignedAnswerEndsTheSession) {
    const StandInNode peer(unsigned_echo);
    auto session = session_with(peer.address());

    EXPECT_THROW((void)session.exchange({request("GET", "/first"), request("GET", "/second")}),
                 PeerSession::Unauthenticated);
    EXPECT_FALSE(session.is_open());
    EXPECT_FALSE(session.was_turned_away());
    EXPECT_THROW((void)session.exchange({request("GET", "/third")}), PeerSession::Ended);
}

TEST_F(PeerSessionTest, AnswerSignedByAnotherNodeEndsTheSession) {
    const StandInNode peer(signed_echo(other_signer()));
    auto session = session_with(peer.address());

    EXPECT_THROW((void)session.exchange({request("GET", "/data/seek")}),
                 PeerSession::Unauthenticated);
    EXPECT_FALSE(session.is_open());
}

TEST_F(PeerSessionTest, AnswerWhoseSignatureFailsEndsTheSession) {
    const StandInNode peer(changed_after_signing(peer_signer()));
    auto session = session_with(peer.address());

    EXPECT_THROW((void)session.exchange({request("GET", "/data/seek")}),
                 PeerSession::Unauthenticated);
    EXPECT_FALSE(session.is_open());
}

TEST_F(PeerSessionTest, AnswerThatCannotBeReadEndsTheSession) {
    const StandInNode peer(unreadable);
    auto session = session_with(peer.address());

    EXPECT_THROW((void)session.exchange({request("GET", "/data/seek")}), PeerSession::Ended);
    EXPECT_FALSE(session.is_open());
}

// One that catches Ended catches this too.
TEST_F(PeerSessionTest, UnsignedAnswerIsOneWayASessionEnds) {
    const StandInNode peer(unsigned_echo);
    auto session = session_with(peer.address());

    EXPECT_THROW((void)session.exchange({request("GET", "/data/seek")}), PeerSession::Ended);
}

// The peer's key should have been fetched before the session began
// (HandshakeProtocol §3), so an answer that cannot be checked with it fails.
TEST_F(PeerSessionTest, AnswerFromAPeerWhoseKeyIsNotHeldEndsTheSession) {
    const StandInNode peer(signed_echo(peer_signer()));
    auto session = session_checking(peer.address(), make_shared<MemorySource>());

    EXPECT_THROW((void)session.exchange({request("GET", "/data/seek")}),
                 PeerSession::Unauthenticated);
    EXPECT_FALSE(session.is_open());
}

TEST_F(PeerSessionTest, AnswerTurningThisNodeAwayIsGiven) {
    const StandInNode peer(turning_away(peer_signer()));
    auto session = session_with(peer.address());

    const auto answers = session.exchange({request("GET", "/data/nodes")});

    ASSERT_EQ(answers.size(), 1U);
    EXPECT_EQ(answers.at(0).body().substr(0, 20), "GET /data/nodes HTTP");
    EXPECT_TRUE(session.was_turned_away());
    EXPECT_FALSE(session.is_open());
}

// The request that could not be signed left the one before it unsent, so
// the peer's first answer is to the request after.
TEST_F(PeerSessionTest, RequestThatCannotBeSignedSendsNone) {
    const StandInNode peer(counting(peer_signer()));
    auto session = session_with(peer.address());

    EXPECT_THROW((void)session.exchange({request("GET", "/data/seek"), request("GET", "data")}),
                 invalid_argument);
    EXPECT_TRUE(session.is_open());

    const auto answers = session.exchange({request("GET", "/data/nodes")});

    ASSERT_EQ(answers.size(), 1U);
    EXPECT_EQ(answers.at(0).body(), "1");
}

TEST_F(PeerSessionTest, CloseEndsTheSession) {
    const StandInNode peer(signed_echo(peer_signer()));
    auto session = session_with(peer.address());

    EXPECT_EQ(session.node_id().to_string(), peer_id().to_string());
    EXPECT_EQ(session.address().to_string(), peer.address().to_string());

    session.close();

    EXPECT_FALSE(session.is_open());
    EXPECT_FALSE(session.was_turned_away());
    EXPECT_THROW((void)session.exchange({request("GET", "/data/seek")}), PeerSession::Ended);
}

TEST_F(PeerSessionTest, DescriptionNamesTheNodeAndWhereItIs) {
    const StandInNode peer(unsigned_echo);
    const auto session = session_with(peer.address());

    EXPECT_EQ(session.description(),
              peer_id().to_string() + " at " + peer.address().to_string());
}

TEST_F(PeerSessionTest, NeedsAConnectionAndANodeId) {
    const StandInNode peer(unsigned_echo);
    const auto keys = make_shared<MemorySource>();
    auto connection = make_unique<PeerConnection>(peer.address(), PeerConnection::Limits{});

    EXPECT_THROW((void)PeerSession(nullptr, peer_id(), peer_signer(), verifier_of(keys)),
                 invalid_argument);
    EXPECT_THROW(
        (void)PeerSession(std::move(connection), Identifier(), peer_signer(), verifier_of(keys)),
        invalid_argument);
}

// The peer's own id matches its node id in every bit, and the other node's
// in fewer, so the sessions with the peer come first.
TEST_F(PeerSessionTest, RankedPutsTheBestMatchesFirstAndLeavesOutThoseNotOpen) {
    const StandInNode first_peer(unsigned_echo);
    const StandInNode second_peer(unsigned_echo);
    const StandInNode other(unsigned_echo);
    const StandInNode closed_peer(unsigned_echo);
    const auto first = shared_session(first_peer.address(), peer_id());
    const auto second = shared_session(second_peer.address(), peer_id());
    const auto other_session = shared_session(other.address(), other_id());
    const auto closed = shared_session(closed_peer.address(), peer_id());

    closed->close();

    const auto ranked =
        PeerSession::open_by_best_match({other_session, nullptr, first, closed, second}, peer_id());

    ASSERT_EQ(ranked.size(), 3U);
    EXPECT_EQ(ranked.at(0), first);
    EXPECT_EQ(ranked.at(1), second);
    EXPECT_EQ(ranked.at(2), other_session);
}

// 8, 9, and a begin with the same bit, and 1 with the other, so the first
// three match f alike, in one bit, and rank by their ids, whatever order they
// are given in.
TEST_F(PeerSessionTest, RankedPutsThoseThatMatchAlikeInTheOrderOfTheirIds) {
    const StandInNode eight_node(unsigned_echo);
    const StandInNode nine_node(unsigned_echo);
    const StandInNode ten_node(unsigned_echo);
    const StandInNode one_node(unsigned_echo);
    const auto eight = shared_session(eight_node.address(), id_of("8"));
    const auto nine = shared_session(nine_node.address(), id_of("9"));
    const auto ten = shared_session(ten_node.address(), id_of("a"));
    const auto one = shared_session(one_node.address(), id_of("1"));
    const vector<shared_ptr<PeerSession>> expected{eight, nine, ten, one};

    EXPECT_EQ(PeerSession::open_by_best_match({one, ten, eight, nine}, id_of("f")), expected);
    EXPECT_EQ(PeerSession::open_by_best_match({nine, eight, ten, one}, id_of("f")), expected);
}

// Both match 9 in all four of its bits, so the second, whose id is later,
// comes after, though it would match more of a longer prefix.
TEST_F(PeerSessionTest, RankedByAPrefixCountsNoMoreThanItsBits) {
    const StandInNode first_node(unsigned_echo);
    const StandInNode second_node(unsigned_echo);
    const StandInNode other_node(unsigned_echo);
    const auto first = shared_session(first_node.address(), id_of("90"));
    const auto second = shared_session(second_node.address(), id_of("99"));
    const auto other = shared_session(other_node.address(), id_of("8"));

    EXPECT_EQ(PeerSession::open_by_best_match({other, second, first}, HashPrefix::parse("9")),
              (vector<shared_ptr<PeerSession>>{first, second, other}));
}
