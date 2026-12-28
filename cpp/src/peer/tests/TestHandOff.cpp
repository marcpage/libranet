#include <gtest/gtest.h>
#include <chrono>
#include <cstddef>
#include <exception>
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

#include "http/Response.hpp"
#include "http/ResponseCode.hpp"
#include "identity/KnownKeys.hpp"
#include "identity/MessageSigner.hpp"
#include "identity/MessageVerifier.hpp"
#include "identity/NodeIdentity.hpp"
#include "net/Address.hpp"
#include "net/ISocket.hpp"
#include "peer/HandOff.hpp"
#include "peer/PeerConnection.hpp"
#include "peer/PeerSession.hpp"
#include "peer/tests/Fixtures.hpp"
#include "storage/Identifier.hpp"
#include "storage/Zlib.hpp"
#include "storage/tests/Fixtures.hpp"
#include "types/Converter.hpp"

using fixtures::MemorySource;
using fixtures::parsed;
using fixtures::read_request;
using fixtures::ScratchDirectory;
using http::Response;
using http::ResponseCode;
using identity::KnownKeys;
using identity::MessageSigner;
using identity::MessageVerifier;
using identity::NodeIdentity;
using net::Address;
using net::ISocket;
using peer::HandOff;
using peer::PeerConnection;
using peer::PeerSession;
using std::exception;
using std::invalid_argument;
using std::make_shared;
using std::make_unique;
using std::mutex;
using std::scoped_lock;
using std::shared_ptr;
using std::size_t;
using std::string;
using std::string_view;
using std::system_error;
using std::thread;
using std::vector;
using std::chrono::seconds;
using storage::Identifier;
using storage::Zlib;
using testing::Test;
using types::Converter;

namespace {

using Session = HandOff::Session;
using Status = ResponseCode::Status;

// How long a test waits, at most, for another thread, so that it fails
// rather than waits forever when what it waits for does not come.
constexpr auto patience = seconds(10);

// What this node holds, and means to let go of.
constexpr string_view content_text = "Content this node lets go of";

// A request as a node was sent it: its request line, and its body.
struct Sent {
    string line;
    string body;
};

// A node on the loopback address that takes one connection, and answers each
// request on it in turn, on a thread of its own, until the connection
// closes. It keeps each request it was sent.
class StandInNode {
public:
    // Answers each request with answer, the text of a response.
    explicit StandInNode(string answer);
    ~StandInNode();

    [[nodiscard]] Address address() const;
    // Each request it has been sent, the first first.
    [[nodiscard]] vector<Sent> requests() const;
    [[nodiscard]] size_t asked() const;

    StandInNode(const StandInNode&) = delete;
    StandInNode& operator=(const StandInNode&) = delete;
    StandInNode(StandInNode&&) = delete;
    StandInNode& operator=(StandInNode&&) = delete;

private:
    ISocket::Ptr m_listener;
    string m_answer;
    mutable mutex m_mutex;
    vector<Sent> m_requests; // Guarded by m_mutex
    thread m_thread;

    void _answer_all();
    void _keep(Sent request);
};

StandInNode::StandInNode(string answer)
    : m_listener(ISocket::bind(Address("127.0.0.1", 0)))
    , m_answer(std::move(answer)) {
    m_listener->listen(1);
    m_thread = thread([this] { _answer_all(); });
}

StandInNode::~StandInNode() {
    m_thread.join();
}

Address StandInNode::address() const {
    return m_listener->local_address();
}

vector<Sent> StandInNode::requests() const {
    const scoped_lock lock(m_mutex);

    return m_requests;
}

size_t StandInNode::asked() const {
    return requests().size();
}

void StandInNode::_answer_all() {
    try {
        const auto connection = m_listener->accept();

        connection->set_receive_timeout(patience);

        while (const auto text = read_request(*connection)) {
            _keep({text->substr(0, text->find("\r\n")), string(parsed(*text).body())});
            connection->send_all(m_answer);
        }
        // The node offering may end the connection while answers are on
        // their way, as a session does once one fails its check.
        // NOLINTNEXTLINE(bugprone-empty-catch)
    } catch (const system_error&) {
    } catch (const exception& error) {
        ADD_FAILURE() << "The node failed to answer: " << error.what();
    }
}

void StandInNode::_keep(Sent request) {
    const scoped_lock lock(m_mutex);

    m_requests.push_back(std::move(request));
}

// The text of an answer of status, with no body, signed by signer.
string answer(const MessageSigner& signer, Status status) {
    Response made;

    made.set_status_code(status);
    made.headers().set("Content-Length", "0");
    signer.sign(made);
    return made.to_string();
}

// The answer of a node that takes what it is offered.
string taking(const MessageSigner& signer) {
    return answer(signer, Status::Created);
}

// The answer of a node that held what it is offered already.
string holding(const MessageSigner& signer) {
    return answer(signer, Status::Ok);
}

// The answer of a node that has no room for what it is offered.
string full(const MessageSigner& signer) {
    return answer(signer, Status::InsufficientStorage);
}

// The request line of a PUT of identifier's content.
string put_of(const Identifier& identifier) {
    return "PUT /data/" + identifier.to_string() + " HTTP/1.1";
}

// The peers sessions names, as they are when the hand-off asks.
HandOff::Peers connected(vector<Session> sessions) {
    return [sessions = std::move(sessions)] { return sessions; };
}

// Each test has this node and two peers, each with a key of its own, a
// store that holds their public keys, and a store of what this node holds,
// which holds the content it lets go of.
class HandOffTest : public Test {
protected:
    HandOffTest()
        : m_keys(make_shared<MemorySource>())
        , m_store(make_shared<MemorySource>())
        , m_this_node(m_directory.path() / "this-node.pem", *m_keys)
        , m_first(m_directory.path() / "first.pem", *m_keys)
        , m_second(m_directory.path() / "second.pem", *m_keys) {
        m_store->put(content_id(), Converter::bytes_of(content_text));
    }

    // A session with peer, at node's address.
    [[nodiscard]] Session session_with(const StandInNode& node, const NodeIdentity& peer) const {
        return make_shared<PeerSession>(
            make_unique<PeerConnection>(node.address(), PeerConnection::Limits{}), peer.id(),
            MessageSigner(m_this_node), MessageVerifier(make_shared<KnownKeys>(m_keys), {}));
    }

    // A hand-off of what store() holds to sessions.
    [[nodiscard]] HandOff hand_off_to(vector<Session> sessions) const {
        return {m_store, connected(std::move(sessions))};
    }

    // Puts peer's public key in store(), as the content its id names, whose
    // hash that peer's id matches best of all, and gives its identifier.
    [[nodiscard]] Identifier hold_key_of(const NodeIdentity& peer) const {
        const auto key = m_keys->get(peer.id());

        EXPECT_TRUE(key);

        if (key) {
            m_store->put(peer.id(), *key);
        }

        return peer.id();
    }

    // The identifier of content_text.
    [[nodiscard]] static Identifier content_id() {
        return Identifier::of(Converter::bytes_of(content_text));
    }

    [[nodiscard]] const shared_ptr<MemorySource>& store() const {
        return m_store;
    }

    [[nodiscard]] const NodeIdentity& first() const {
        return m_first;
    }

    [[nodiscard]] const NodeIdentity& second() const {
        return m_second;
    }

private:
    ScratchDirectory m_directory;
    shared_ptr<MemorySource> m_keys;
    shared_ptr<MemorySource> m_store;
    NodeIdentity m_this_node;
    NodeIdentity m_first;
    NodeIdentity m_second;
};

} // namespace

// NOLINTBEGIN(bugprone-unchecked-optional-access)

TEST_F(HandOffTest, PeerThatTakesItIsNamed) {
    const StandInNode peer(taking(MessageSigner(first())));
    const auto hand_off = hand_off_to({session_with(peer, first())});
    const auto taker = hand_off.hand_off(content_id());

    ASSERT_TRUE(taker);
    EXPECT_EQ(taker->to_string(), first().id().to_string());
    ASSERT_EQ(peer.asked(), 1U);
    EXPECT_EQ(peer.requests().at(0).line, put_of(content_id()));
    EXPECT_EQ(peer.requests().at(0).body, content_text);
    EXPECT_TRUE(store()->has(content_id()));
}

// A peer that answers it holds the content already has taken it.
TEST_F(HandOffTest, PeerThatHoldsItTakesIt) {
    const StandInNode peer(holding(MessageSigner(first())));
    const auto hand_off = hand_off_to({session_with(peer, first())});
    const auto taker = hand_off.hand_off(content_id());

    ASSERT_TRUE(taker);
    EXPECT_EQ(taker->to_string(), first().id().to_string());
}

// Content kept compressed is offered as it is kept, as a peer checks either
// (HttpApi §7.1).
TEST_F(HandOffTest, ContentIsOfferedAsStored) {
    const auto compressed = Converter::text_of(
        Zlib::compress(Converter::bytes_of(content_text), Zlib::balanced_level));
    const StandInNode peer(taking(MessageSigner(first())));
    const auto hand_off = hand_off_to({session_with(peer, first())});

    store()->put(content_id(), Converter::bytes_of(compressed));

    EXPECT_TRUE(hand_off.hand_off(content_id()));
    ASSERT_EQ(peer.asked(), 1U);
    EXPECT_EQ(peer.requests().at(0).body, compressed);
}

// The content offered is the second peer's key, which its id names, so its
// id matches best, though the first peer is connected first.
TEST_F(HandOffTest, BestMatchIsOfferedItFirst) {
    const auto offered = hold_key_of(second());
    const StandInNode first_peer(taking(MessageSigner(first())));
    const StandInNode second_peer(taking(MessageSigner(second())));
    const auto hand_off =
        hand_off_to({session_with(first_peer, first()), session_with(second_peer, second())});
    const auto taker = hand_off.hand_off(offered);

    ASSERT_TRUE(taker);
    EXPECT_EQ(taker->to_string(), second().id().to_string());
    EXPECT_EQ(first_peer.asked(), 0U);
    ASSERT_EQ(second_peer.asked(), 1U);
    EXPECT_EQ(second_peer.requests().at(0).line, put_of(offered));
}

TEST_F(HandOffTest, PeerThatDoesNotTakeItIsPassedOver) {
    const auto offered = hold_key_of(second());
    const StandInNode first_peer(taking(MessageSigner(first())));
    const StandInNode second_peer(full(MessageSigner(second())));
    const auto hand_off =
        hand_off_to({session_with(first_peer, first()), session_with(second_peer, second())});
    const auto taker = hand_off.hand_off(offered);

    ASSERT_TRUE(taker);
    EXPECT_EQ(taker->to_string(), first().id().to_string());
    EXPECT_EQ(second_peer.asked(), 1U);
    ASSERT_EQ(first_peer.asked(), 1U);
    EXPECT_EQ(first_peer.requests().at(0).line, put_of(offered));
}

// The second peer, whose id the content offered names, is offered it first,
// and its unsigned answer ends its session.
TEST_F(HandOffTest, PeerThatCannotBeAskedIsPassedOver) {
    const auto offered = hold_key_of(second());
    const StandInNode first_peer(taking(MessageSigner(first())));
    const StandInNode second_peer("HTTP/1.1 201 Created\r\nContent-Length: 0\r\n\r\n");
    const auto second_session = session_with(second_peer, second());
    const auto hand_off = hand_off_to({session_with(first_peer, first()), second_session});
    const auto taker = hand_off.hand_off(offered);

    ASSERT_TRUE(taker);
    EXPECT_EQ(taker->to_string(), first().id().to_string());
    EXPECT_EQ(second_peer.asked(), 1U);
    EXPECT_FALSE(second_session->is_open());
    EXPECT_EQ(first_peer.asked(), 1U);
}

TEST_F(HandOffTest, ClosedSessionIsNotOffered) {
    const StandInNode first_peer(taking(MessageSigner(first())));
    const StandInNode second_peer(taking(MessageSigner(second())));
    const auto first_session = session_with(first_peer, first());
    const auto hand_off =
        hand_off_to({first_session, nullptr, session_with(second_peer, second())});

    first_session->close();

    const auto taker = hand_off.hand_off(content_id());

    ASSERT_TRUE(taker);
    EXPECT_EQ(taker->to_string(), second().id().to_string());
    EXPECT_EQ(first_peer.asked(), 0U);
    EXPECT_EQ(second_peer.asked(), 1U);
}

// NOLINTEND(bugprone-unchecked-optional-access)

TEST_F(HandOffTest, NoneTakingItIsSaid) {
    const StandInNode first_peer(full(MessageSigner(first())));
    const StandInNode second_peer(full(MessageSigner(second())));
    const auto hand_off =
        hand_off_to({session_with(first_peer, first()), session_with(second_peer, second())});

    EXPECT_FALSE(hand_off.hand_off(content_id()));
    EXPECT_EQ(first_peer.asked(), 1U);
    EXPECT_EQ(second_peer.asked(), 1U);
    EXPECT_TRUE(store()->has(content_id()));
}

TEST_F(HandOffTest, NoPeerIsNoneTakingIt) {
    const auto hand_off = hand_off_to({});

    EXPECT_FALSE(hand_off.hand_off(content_id()));
}

TEST_F(HandOffTest, ContentNotHeldIsNotOffered) {
    const StandInNode peer(taking(MessageSigner(first())));
    const auto hand_off = hand_off_to({session_with(peer, first())});

    EXPECT_FALSE(hand_off.hand_off(Identifier::of(Converter::bytes_of("Not held"))));
    EXPECT_EQ(peer.asked(), 0U);
}

TEST_F(HandOffTest, NeedsAStoreAndPeers) {
    EXPECT_THROW((void)HandOff(nullptr, connected({})), invalid_argument);
    EXPECT_THROW((void)HandOff(store(), nullptr), invalid_argument);
}
