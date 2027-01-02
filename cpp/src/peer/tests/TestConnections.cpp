#include <gtest/gtest.h>
#include <algorithm>
#include <chrono>
#include <cstddef>
#include <exception>
#include <iterator>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "http/Request.hpp"
#include "http/Response.hpp"
#include "http/ResponseCode.hpp"
#include "identity/KnownKeys.hpp"
#include "identity/MessageSigner.hpp"
#include "identity/MessageVerifier.hpp"
#include "identity/NodeIdentity.hpp"
#include "msg/Channel.hpp"
#include "msg/Message.hpp"
#include "net/Address.hpp"
#include "net/ISocket.hpp"
#include "peer/Connections.hpp"
#include "peer/tests/Fixtures.hpp"
#include "protocol/NodeList.hpp"
#include "protocol/SeekList.hpp"
#include "stats/NodeAddresses.hpp"
#include "stats/Recorder.hpp"
#include "storage/Identifier.hpp"
#include "storage/tests/Fixtures.hpp"
#include "types/Converter.hpp"

using fixtures::MemorySource;
using fixtures::parsed;
using fixtures::read_request;
using fixtures::ScratchDirectory;
using fixtures::texts_of;
using http::Request;
using http::Response;
using http::ResponseCode;
using identity::KnownKeys;
using identity::MessageSigner;
using identity::MessageVerifier;
using identity::NodeIdentity;
using msg::Channel;
using net::Address;
using net::ISocket;
using peer::Connections;
using protocol::NodeList;
using protocol::SeekList;
using stats::NodeAddresses;
using stats::Recorder;
using std::back_inserter;
using std::count;
using std::exception;
using std::invalid_argument;
using std::make_shared;
using std::make_unique;
using std::mutex;
using std::nullopt;
using std::scoped_lock;
using std::shared_ptr;
using std::size_t;
using std::string;
using std::thread;
using std::to_string;
using std::transform;
using std::unique_ptr;
using std::vector;
using std::chrono::seconds;
using std::chrono::steady_clock;
using std::this_thread::sleep_for;
using storage::Identifier;
using testing::Test;
using types::Converter;
using namespace std::chrono_literals;

// The tests take these, which connections post from another file, so nothing
// here would make their messages' virtual to_string(), which next<>() casts
// to.
template class msg::Message<Connections::AddressDialed>;
template class msg::Message<Recorder::ConnectionFailed>;
template class msg::Message<Recorder::ConnectionOpened>;
template class msg::Message<Connections::PeersConnected>;

namespace {

using AddressDialed = Connections::AddressDialed;
using Candidate = NodeAddresses::Candidate;
using CandidatesUpdated = Recorder::CandidatesUpdated;
using ConnectionFailed = Recorder::ConnectionFailed;
using ConnectionOpened = Recorder::ConnectionOpened;
using DialRequested = Connections::DialRequested;
using NodesUpdated = Recorder::NodesUpdated;
using Outcome = AddressDialed::Outcome;
using PeersConnected = Connections::PeersConnected;
using Seed = Connections::Seed;
using Status = ResponseCode::Status;

// How long a test waits, at most, for what it expects, so that it fails
// rather than waits forever when it does not come.
constexpr auto patience = seconds(10);
// How long a test waits for what it expects not to come.
constexpr auto quiet = 300ms;
// How often a test looks again for what it waits for.
constexpr auto poll_interval = 10ms;
// How often connections are checked in the tests: often, so that a test
// waits little for what a check finds.
constexpr auto check_interval = 10ms;
// How long a node rests in the tests that wait for it to be dialed again.
constexpr auto short_rest = 10ms;
// How often a peer's seek list is read again in the test of that: often,
// so that it is read several times while the test waits.
constexpr auto seek_refresh = 20ms;

// The endpoints this node names itself at, and another node at.
constexpr auto own_endpoint = "http://198.51.100.1:4300";
constexpr auto other_endpoint = "http://203.0.113.7:4300";

// The request's method and target.
string line_of(const Request& request) {
    return string(request.method()) + " " + string(request.uri());
}

// An answer of status with the body, and its length.
Response answer(Status status, string body = "") {
    Response made;

    made.set_status_code(status);
    made.headers().set("Content-Length", to_string(body.size()));
    made.set_body(std::move(body));
    return made;
}

// Where the content identifier names is.
string data_path(const Identifier& identifier) {
    return "/data/" + identifier.to_string();
}

// The endpoint of address, on the loopback address.
string endpoint_of(const Address& address) {
    return "http://127.0.0.1:" + to_string(address.port());
}

// A socket on the loopback address that takes no connection, so that
// nothing answers at its endpoint while it is held.
ISocket::Ptr refusing() {
    return ISocket::bind(Address("127.0.0.1", 0));
}

// The endpoint and node id of each entry of list, in order.
vector<string> entries_of(const NodeList& list) {
    vector<string> entries;

    transform(list.entries().begin(), list.entries().end(), back_inserter(entries),
              [](const NodeList::Entry& entry) {
        return entry.endpoint + "=" + entry.node_id.to_string();
    });
    return entries;
}

// Waits for condition, and says whether it came within patience.
template<typename Condition>
bool eventually(const Condition& condition) {
    const auto until = steady_clock::now() + patience;

    while (!condition()) {
        if (steady_clock::now() >= until) {
            return false;
        }

        sleep_for(poll_interval);
    }

    return true;
}

// A node on the loopback address that answers as identity, which must
// outlive it, on a thread of its own, one connection after another. Each
// answer is signed: a PUT is 201, a GET of its key is the key, a GET of its
// seek list is what it seeks, if anything, a POST of a node list is 202, and
// anything else 404. It keeps each request it is sent.
class StandInNode {
public:
    explicit StandInNode(const NodeIdentity& identity, SeekList sought = {});
    ~StandInNode();

    [[nodiscard]] string endpoint() const;
    // The requests it was sent, in the order they came.
    [[nodiscard]] vector<Request> requests() const;
    // The method and target of each request it was sent, in order.
    [[nodiscard]] vector<string> asked() const;
    // How many connections it took.
    [[nodiscard]] size_t accepted() const;
    // Ends the connection it is serving, if any.
    void hang_up();
    // Answers the next request as one whose signature fails, and ends its
    // connection.
    void refuse_next_signature();

    StandInNode(const StandInNode&) = delete;
    StandInNode& operator=(const StandInNode&) = delete;
    StandInNode(StandInNode&&) = delete;
    StandInNode& operator=(StandInNode&&) = delete;

private:
    const NodeIdentity* m_identity;
    SeekList m_sought;
    MessageSigner m_signer;
    ISocket::Ptr m_listener;
    mutable mutex m_mutex;
    vector<Request> m_requests; // Guarded by m_mutex
    size_t m_accepted = 0;      // Guarded by m_mutex
    ISocket::Ptr m_connection;  // Guarded by m_mutex: the one served now
    bool m_stopping = false;    // Guarded by m_mutex
    bool m_refusing = false;    // Guarded by m_mutex: the next signature
    thread m_thread;

    void _serve(ISocket& connection);
    [[nodiscard]] Response _answer(const Request& request) const;
};

StandInNode::StandInNode(const NodeIdentity& identity, SeekList sought)
    : m_identity(&identity)
    , m_sought(std::move(sought))
    , m_signer(identity)
    , m_listener(ISocket::bind(Address("127.0.0.1", 0))) {
    m_listener->listen(4);
    m_thread = thread([this] {
        while (true) {
            ISocket::Ptr connection;

            try {
                connection = m_listener->accept();
            } catch (const exception& error) {
                ADD_FAILURE() << "The node failed to take a connection: " << error.what();
                return;
            }

            ISocket* serving = nullptr;

            {
                const scoped_lock lock(m_mutex);

                if (m_stopping) {
                    return;
                }

                ++m_accepted;
                m_connection = std::move(connection);
                serving = m_connection.get();
            }

            _serve(*serving);

            // Closed holding the lock, so that hang_up() never ends a
            // connection as it closes.
            const scoped_lock lock(m_mutex);
            m_connection.reset();
        }
    });
}

StandInNode::~StandInNode() {
    {
        const scoped_lock lock(m_mutex);

        m_stopping = true;

        if (m_connection) {
            m_connection->shutdown();
        }
    }

    // A connection wakes the thread waiting to take one, to see it is to
    // stop.
    try {
        (void)ISocket::connect(m_listener->local_address(), patience);
    } catch (const exception& error) {
        ADD_FAILURE() << "Could not wake the node: " << error.what();
    }

    m_thread.join();
}

string StandInNode::endpoint() const {
    return endpoint_of(m_listener->local_address());
}

vector<Request> StandInNode::requests() const {
    const scoped_lock lock(m_mutex);

    return m_requests;
}

vector<string> StandInNode::asked() const {
    const auto sent = requests();
    vector<string> lines;

    transform(sent.begin(), sent.end(), back_inserter(lines), &line_of);
    return lines;
}

size_t StandInNode::accepted() const {
    const scoped_lock lock(m_mutex);

    return m_accepted;
}

void StandInNode::hang_up() {
    const scoped_lock lock(m_mutex);

    if (m_connection) {
        m_connection->shutdown();
    }
}

void StandInNode::refuse_next_signature() {
    const scoped_lock lock(m_mutex);

    m_refusing = true;
}

// Answers each request on connection until it closes, is hung up, is idle
// too long, or a signature is refused.
void StandInNode::_serve(ISocket& connection) {
    try {
        connection.set_receive_timeout(patience);

        while (const auto text = read_request(connection)) {
            auto request = parsed(*text);
            auto reply = _answer(request);
            bool refused = false;

            {
                const scoped_lock lock(m_mutex);
                m_requests.push_back(std::move(request));
                refused = m_refusing;
                m_refusing = false;
            }

            if (refused) {
                reply = answer(Status::Unauthorized);
                reply.headers().set("Connection", "close");
                m_signer.sign(reply);
            }

            connection.send_all(reply.to_string());

            if (refused) {
                return;
            }
        }
        // Connections end the connection as they go, or it was hung up.
        // NOLINTNEXTLINE(bugprone-empty-catch)
    } catch (const exception&) {
    }
}

Response StandInNode::_answer(const Request& request) const {
    const auto line = line_of(request);
    auto reply = answer(Status::NotFound);

    if ("PUT" == request.method()) {
        reply = answer(Status::Created);
    } else if ("GET " + data_path(m_identity->id()) == line) {
        reply = answer(Status::Ok, m_identity->public_pem());
    } else if ("GET /data/seek" == line && !m_sought.data().empty()) {
        reply = answer(Status::Ok, m_sought.body().text);
    } else if ("POST /data/nodes" == line) {
        reply = answer(Status::Accepted);
    }

    m_signer.sign(reply);
    return reply;
}

// Each test has this node, with a store that holds its key, and two other
// nodes, whose keys are in a store of their own, so that first contact
// fetches them.
class ConnectionsTest : public Test {
protected:
    ConnectionsTest()
        : m_store(make_shared<MemorySource>())
        , m_peer_store(make_shared<MemorySource>())
        , m_this_node(m_directory.path() / "this-node.pem", *m_store)
        , m_peer(m_directory.path() / "peer.pem", *m_peer_store)
        , m_other(m_directory.path() / "other.pem", *m_peer_store) {}

    // The settings the tests use: a node that fails, or whose connection
    // closes, rests longer than any test runs, and connections are checked
    // often.
    [[nodiscard]] static Connections::Settings settings(vector<Seed> seeds = {}) {
        Connections::Settings made;

        made.rests.retry_delay_ms = 1h;
        made.rests.turned_away_rest_ms = 1h;
        made.limits.connect_timeout_ms = 2s;
        made.limits.request_timeout_ms = patience;
        made.seeds = std::move(seeds);
        made.check_interval_ms = check_interval;
        return made;
    }

    // Connections of this node, naming itself at own_endpoint.
    [[nodiscard]] unique_ptr<Connections> connections(vector<Seed> seeds = {}) const {
        return connections_with(settings(std::move(seeds)));
    }

    [[nodiscard]] unique_ptr<Connections>
    connections_with(Connections::Settings with) const {
        return make_unique<Connections>(m_this_node, vector<string>{own_endpoint},
                                        m_store, m_store, verifier(), std::move(with));
    }

    [[nodiscard]] MessageVerifier verifier() const {
        return {make_shared<KnownKeys>(m_store), {}};
    }

    // The request putting this node's key, and the one getting node's.
    [[nodiscard]] string put_line() const {
        return "PUT " + data_path(m_this_node.id());
    }

    [[nodiscard]] static string key_line(const NodeIdentity& node) {
        return "GET " + data_path(node.id());
    }

    [[nodiscard]] const NodeIdentity& this_node() const {
        return m_this_node;
    }

    [[nodiscard]] const NodeIdentity& peer() const {
        return m_peer;
    }

    [[nodiscard]] const NodeIdentity& other() const {
        return m_other;
    }

private:
    ScratchDirectory m_directory;
    shared_ptr<MemorySource> m_store;
    shared_ptr<MemorySource> m_peer_store;
    NodeIdentity m_this_node;
    NodeIdentity m_peer;
    NodeIdentity m_other;
};

// Posts the candidates, as stats::Recorder does.
void post_candidates(vector<Candidate> candidates) {
    Channel::post(CandidatesUpdated::name, CandidatesUpdated{std::move(candidates)});
}

// Asks for endpoint to be dialed, as config::ConnectHandler does.
void request_dial(const string& dial_id, const string& endpoint) {
    Channel::post(DialRequested::name, DialRequested{dial_id, endpoint});
}

// The node list posted in each POST /data/nodes node was sent, in order.
vector<NodeList> lists_posted(const StandInNode& node) {
    vector<NodeList> lists;

    for (const auto& request : node.requests()) {
        if ("POST /data/nodes" == line_of(request)) {
            lists.push_back(NodeList::from_body(request.body()));
        }
    }

    return lists;
}

} // namespace

// NOLINTBEGIN(bugprone-unchecked-optional-access)

TEST_F(ConnectionsTest, NoPeersAreConnectedAsItStarts) {
    Channel connected(PeersConnected::name);
    const auto made = connections();
    const auto posted = connected.next<PeersConnected>(patience);

    ASSERT_TRUE(posted.has_value());
    EXPECT_TRUE(posted->node_ids.empty());
}

TEST_F(ConnectionsTest, CheckIntervalOfZeroIsRefused) {
    auto refused = settings();

    refused.check_interval_ms = 0ms;
    EXPECT_THROW(Connections(this_node(), {own_endpoint},
                             make_shared<MemorySource>(), make_shared<MemorySource>(),
                             verifier(), refused),
                 invalid_argument);
}

TEST_F(ConnectionsTest, CandidateIsDialedAndFirstContactMade) {
    const StandInNode node(peer());
    Channel opened(ConnectionOpened::name);
    Channel connected(PeersConnected::name);
    const auto made = connections();

    post_candidates({{peer().id(), {node.endpoint()}}});

    const auto reached = opened.next<ConnectionOpened>(patience);
    const auto first = connected.next<PeersConnected>(patience);
    const auto then = connected.next<PeersConnected>(patience);

    ASSERT_TRUE(reached.has_value());
    EXPECT_EQ(reached->node_id.to_string(), peer().id().to_string());
    EXPECT_EQ(reached->endpoint, node.endpoint());
    ASSERT_TRUE(first.has_value());
    EXPECT_TRUE(first->node_ids.empty());
    ASSERT_TRUE(then.has_value());
    EXPECT_EQ(texts_of(then->node_ids), vector<string>{peer().id().to_string()});
    EXPECT_EQ(node.asked(), (vector<string>{put_line(), key_line(peer()),
                                            "POST /data/nodes", "GET /data/seek",
                                            "GET /data/nodes"}));
}

// A peer is given nothing that only the key store holds, where its key is
// kept.
TEST_F(ConnectionsTest, PeersAreGivenWhatTheStoreHoldsAndTheirKeysAreKeptInTheKeyStore) {
    const auto store = make_shared<MemorySource>();
    const auto key_store = make_shared<MemorySource>();
    const auto shown_body = Converter::bytes_of("shown");
    const auto hidden_body = Converter::bytes_of("hidden");
    const auto shown = Identifier::of(shown_body);
    const auto hidden = Identifier::of(hidden_body);

    store->put(shown, shown_body);
    key_store->put(hidden, hidden_body);

    const StandInNode node(peer(), SeekList({hidden, shown}, {}));
    Channel opened(ConnectionOpened::name);
    const Connections made(this_node(), {own_endpoint}, store, key_store,
                           {make_shared<KnownKeys>(key_store), {}}, settings());

    post_candidates({{peer().id(), {node.endpoint()}}});

    ASSERT_TRUE(opened.next<ConnectionOpened>(patience).has_value());
    EXPECT_TRUE(key_store->has(peer().id()));
    EXPECT_FALSE(store->has(peer().id()));
    EXPECT_TRUE(eventually([&node, &shown] {
        const auto asked = node.asked();

        return 1 == count(asked.begin(), asked.end(), "PUT " + data_path(shown));
    }));

    const auto asked = node.asked();

    EXPECT_EQ(count(asked.begin(), asked.end(), "PUT " + data_path(hidden)), 0);
}

TEST_F(ConnectionsTest, NothingIsDialedBeforeTheCandidatesCome) {
    const StandInNode node(peer());
    const auto made = connections({{node.endpoint()}});

    sleep_for(quiet);
    EXPECT_EQ(node.accepted(), 0U);
}

TEST_F(ConnectionsTest, OwnEndpointsArePostedBeforeTheNodeList) {
    const StandInNode node(peer());
    Channel opened(ConnectionOpened::name);
    const auto made = connections();

    post_candidates({{peer().id(), {node.endpoint()}}});
    ASSERT_TRUE(opened.next<ConnectionOpened>(patience).has_value());

    const auto posted = lists_posted(node);

    ASSERT_EQ(posted.size(), 1U);
    EXPECT_EQ(entries_of(posted.front()),
              vector<string>{string(own_endpoint) + "="
                             + this_node().id().to_string()});
}

TEST_F(ConnectionsTest, NodeListIsPostedAtFirstContact) {
    const StandInNode node(peer());
    Channel opened(ConnectionOpened::name);
    const auto made = connections();
    NodeList nodes(this_node().id(), {own_endpoint});

    nodes.add(other_endpoint, other().id());
    Channel::post(NodesUpdated::name, NodesUpdated{nodes, nodes});
    post_candidates({{peer().id(), {node.endpoint()}}});
    ASSERT_TRUE(opened.next<ConnectionOpened>(patience).has_value());

    const auto posted = lists_posted(node);

    ASSERT_EQ(posted.size(), 1U);
    EXPECT_EQ(entries_of(posted.front()), entries_of(nodes));
}

TEST_F(ConnectionsTest, EntriesNewlyNamedArePostedToThePeers) {
    const StandInNode node(peer());
    Channel opened(ConnectionOpened::name);
    const auto made = connections();
    NodeList added;

    post_candidates({{peer().id(), {node.endpoint()}}});
    ASSERT_TRUE(opened.next<ConnectionOpened>(patience).has_value());

    added.add(other_endpoint, other().id());
    Channel::post(NodesUpdated::name, NodesUpdated{added, added});
    ASSERT_TRUE(eventually([&node] { return lists_posted(node).size() >= 2; }));

    EXPECT_EQ(entries_of(lists_posted(node).at(1)),
              (vector<string>{
                  string(own_endpoint) + "=" + this_node().id().to_string(),
                  string(other_endpoint) + "=" + other().id().to_string()}));
}

TEST_F(ConnectionsTest, EndpointsAreTriedInTurn) {
    const StandInNode node(peer());
    const auto refused = refusing();
    const auto unanswered = endpoint_of(refused->local_address());
    Channel failed(ConnectionFailed::name);
    Channel opened(ConnectionOpened::name);
    const auto made = connections();

    post_candidates({{peer().id(), {unanswered, node.endpoint()}}});

    const auto missed = failed.next<ConnectionFailed>(patience);
    const auto reached = opened.next<ConnectionOpened>(patience);

    ASSERT_TRUE(missed.has_value());
    EXPECT_EQ(missed->node_id.to_string(), peer().id().to_string());
    EXPECT_EQ(missed->endpoint, unanswered);
    ASSERT_TRUE(reached.has_value());
    EXPECT_EQ(reached->node_id.to_string(), peer().id().to_string());
    EXPECT_EQ(reached->endpoint, node.endpoint());
}

TEST_F(ConnectionsTest, NodeNotReachedRests) {
    const auto refused = refusing();
    const auto unanswered = endpoint_of(refused->local_address());
    Channel failed(ConnectionFailed::name);
    const auto made = connections();

    post_candidates({{peer().id(), {unanswered}}});
    ASSERT_TRUE(failed.next<ConnectionFailed>(patience).has_value());

    post_candidates({{peer().id(), {unanswered}}});
    EXPECT_FALSE(failed.next<ConnectionFailed>(quiet).has_value());
}

TEST_F(ConnectionsTest, AnotherNodeAnsweringFailsTheNodeDialed) {
    const StandInNode node(peer());
    Channel failed(ConnectionFailed::name);
    Channel opened(ConnectionOpened::name);
    const auto made = connections();

    post_candidates({{other().id(), {node.endpoint()}}});

    const auto missed = failed.next<ConnectionFailed>(patience);
    const auto reached = opened.next<ConnectionOpened>(patience);

    ASSERT_TRUE(missed.has_value());
    EXPECT_EQ(missed->node_id.to_string(), other().id().to_string());
    EXPECT_EQ(missed->endpoint, node.endpoint());
    ASSERT_TRUE(reached.has_value());
    EXPECT_EQ(reached->node_id.to_string(), peer().id().to_string());
    EXPECT_EQ(reached->endpoint, node.endpoint());
}

TEST_F(ConnectionsTest, ThisNodeIsNotTakenIn) {
    const StandInNode node(this_node());
    Channel failed(ConnectionFailed::name);
    Channel opened(ConnectionOpened::name);
    Channel connected(PeersConnected::name);
    const auto made = connections();

    post_candidates({{peer().id(), {node.endpoint()}}});

    const auto missed = failed.next<ConnectionFailed>(patience);

    ASSERT_TRUE(missed.has_value());
    EXPECT_EQ(missed->node_id.to_string(), peer().id().to_string());
    EXPECT_FALSE(opened.next<ConnectionOpened>(quiet).has_value());
    ASSERT_TRUE(connected.next<PeersConnected>(patience).has_value());
    EXPECT_FALSE(connected.next<PeersConnected>(quiet).has_value());
}

TEST_F(ConnectionsTest, ClosedConnectionLeavesThePeersAndRests) {
    StandInNode node(peer());
    Channel opened(ConnectionOpened::name);
    Channel connected(PeersConnected::name);
    const auto made = connections();

    post_candidates({{peer().id(), {node.endpoint()}}});
    ASSERT_TRUE(opened.next<ConnectionOpened>(patience).has_value());
    ASSERT_TRUE(connected.next<PeersConnected>(patience).has_value());
    ASSERT_TRUE(connected.next<PeersConnected>(patience).has_value());

    node.hang_up();

    const auto left = connected.next<PeersConnected>(patience);

    ASSERT_TRUE(left.has_value());
    EXPECT_TRUE(left->node_ids.empty());

    post_candidates({{peer().id(), {node.endpoint()}}});
    sleep_for(quiet);
    EXPECT_EQ(node.accepted(), 1U);
}

// A node that refuses this node's signature, as when either's clock is wrong,
// rests as one whose connection closed, not as one that turned this node away.
TEST_F(ConnectionsTest, NodeRefusingASignatureIsDialedAgainAfterTheRetryDelay) {
    StandInNode node(peer());
    Channel opened(ConnectionOpened::name);
    auto with = settings();

    with.rests.retry_delay_ms = short_rest;

    const auto made = connections_with(std::move(with));
    NodeList added;

    post_candidates({{peer().id(), {node.endpoint()}}});
    ASSERT_TRUE(opened.next<ConnectionOpened>(patience).has_value());

    node.refuse_next_signature();
    added.add(other_endpoint, other().id());
    Channel::post(NodesUpdated::name, NodesUpdated{added, added});

    EXPECT_TRUE(opened.next<ConnectionOpened>(patience).has_value());
}

// A node that failed too often is no longer dialed, so a signature that fails
// while a clock is wrong is not counted, or its peers would be lost for good.
TEST_F(ConnectionsTest, NodeRefusingASignatureAsItIsDialedDoesNotFail) {
    StandInNode node(peer());
    Channel failed(ConnectionFailed::name);
    Channel opened(ConnectionOpened::name);
    auto with = settings();

    with.rests.retry_delay_ms = short_rest;

    const auto made = connections_with(std::move(with));

    node.refuse_next_signature();
    post_candidates({{peer().id(), {node.endpoint()}}});

    EXPECT_TRUE(opened.next<ConnectionOpened>(patience).has_value());
    EXPECT_EQ(node.accepted(), 2U);
    EXPECT_FALSE(failed.next<ConnectionFailed>(0ms).has_value());
}

TEST_F(ConnectionsTest, SeedsAreDialedWhileNoNodeIsKnown) {
    const StandInNode node(peer());
    Channel opened(ConnectionOpened::name);
    const auto made = connections({{node.endpoint()}});

    post_candidates({});

    const auto reached = opened.next<ConnectionOpened>(patience);

    ASSERT_TRUE(reached.has_value());
    EXPECT_EQ(reached->node_id.to_string(), peer().id().to_string());
    EXPECT_EQ(reached->endpoint, node.endpoint());
}

TEST_F(ConnectionsTest, SeedsAreNotDialedWhileANodeIsKnown) {
    const StandInNode seed(other());
    const StandInNode node(peer());
    Channel opened(ConnectionOpened::name);
    const auto made = connections({{seed.endpoint()}});

    post_candidates({{peer().id(), {node.endpoint()}}});

    const auto reached = opened.next<ConnectionOpened>(patience);

    ASSERT_TRUE(reached.has_value());
    EXPECT_EQ(reached->node_id.to_string(), peer().id().to_string());
    sleep_for(quiet);
    EXPECT_EQ(seed.accepted(), 0U);
}

// Only a seed whose node id is known has a node to fail.
TEST_F(ConnectionsTest, SeedNotReachedFailsOnlyAKnownNode) {
    const auto refused_known = refusing();
    const auto refused_unknown = refusing();
    const auto known = endpoint_of(refused_known->local_address());
    const auto unknown = endpoint_of(refused_unknown->local_address());
    Channel failed(ConnectionFailed::name);
    const auto made = connections({{known, peer().id()}, {unknown}});

    post_candidates({});

    const auto missed = failed.next<ConnectionFailed>(patience);

    ASSERT_TRUE(missed.has_value());
    EXPECT_EQ(missed->node_id.to_string(), peer().id().to_string());
    EXPECT_EQ(missed->endpoint, known);
    EXPECT_FALSE(failed.next<ConnectionFailed>(quiet).has_value());
}

TEST_F(ConnectionsTest, SessionsAreThoseOfTheNodesConnected) {
    StandInNode node(peer());
    Channel connected(PeersConnected::name);
    const auto made = connections();

    EXPECT_TRUE(made->open_sessions().empty());
    EXPECT_TRUE(made->connected_ids().empty());

    post_candidates({{peer().id(), {node.endpoint()}}});
    ASSERT_TRUE(connected.next<PeersConnected>(patience).has_value());
    ASSERT_TRUE(connected.next<PeersConnected>(patience).has_value());

    const auto sessions = made->open_sessions();

    ASSERT_EQ(sessions.size(), 1U);
    EXPECT_EQ(sessions.front()->node_id().to_string(), peer().id().to_string());
    EXPECT_TRUE(sessions.front()->is_open());
    EXPECT_EQ(texts_of(made->connected_ids()), vector<string>{peer().id().to_string()});

    node.hang_up();

    const auto left = connected.next<PeersConnected>(patience);

    ASSERT_TRUE(left.has_value());
    EXPECT_TRUE(left->node_ids.empty());
    EXPECT_TRUE(made->open_sessions().empty());
    EXPECT_TRUE(made->connected_ids().empty());
}

// Each node's seek list is read at first contact, and again every
// peers.seek_refresh_seconds while its connection lasts (HandshakeProtocol
// §3.3).
TEST_F(ConnectionsTest, SeekListsAreReadAgainWhileConnected) {
    const StandInNode node(peer());
    Channel opened(ConnectionOpened::name);
    auto often = settings();

    often.fulfiller.refresh_ms = seek_refresh;

    const auto made = connections_with(often);
    const auto seek_reads = [&node] {
        const auto asked = node.asked();

        return count(asked.begin(), asked.end(), "GET /data/seek");
    };

    post_candidates({{peer().id(), {node.endpoint()}}});
    ASSERT_TRUE(opened.next<ConnectionOpened>(patience).has_value());
    EXPECT_TRUE(eventually([&seek_reads] { return seek_reads() >= 3; })) << seek_reads();
}

// Stopping closes the connections, so that nothing waits on them.
TEST_F(ConnectionsTest, StoppingClosesTheConnections) {
    const StandInNode node(peer());
    Channel connected(PeersConnected::name);
    auto made = connections();

    post_candidates({{peer().id(), {node.endpoint()}}});
    ASSERT_TRUE(connected.next<PeersConnected>(patience).has_value());
    ASSERT_TRUE(connected.next<PeersConnected>(patience).has_value());

    const auto sessions = made->open_sessions();

    ASSERT_EQ(sessions.size(), 1U);
    made.reset();
    EXPECT_FALSE(sessions.front()->is_open());
}

// A node that takes the connection and never answers does not hold up
// closing, and is not posted as failing.
TEST_F(ConnectionsTest, ClosingEndsAFirstContactLeftUnanswered) {
    const auto silent = ISocket::bind(Address("127.0.0.1", 0));
    Channel failed(ConnectionFailed::name);
    auto unhurried = settings();

    silent->listen(1);
    unhurried.limits.request_timeout_ms = 2 * patience;

    auto made = connections_with(unhurried);

    post_candidates({{peer().id(), {endpoint_of(silent->local_address())}}});

    const auto connection = silent->accept();

    connection->set_receive_timeout(patience);
    ASSERT_TRUE(read_request(*connection).has_value());

    const auto closing = steady_clock::now();

    made->close();
    made.reset();

    EXPECT_LT(steady_clock::now() - closing, patience);
    EXPECT_FALSE(failed.next<ConnectionFailed>(quiet).has_value());
}

// Between closing and being destroyed, as while the node's other parts stop.
TEST_F(ConnectionsTest, AddressAskedForOnceClosedIsUnreachedAtOnce) {
    const StandInNode node(peer());
    Channel dialed(AddressDialed::name);
    const auto made = connections();

    made->close();
    request_dial("late", node.endpoint());

    const auto outcome = dialed.next<AddressDialed>(patience);

    ASSERT_TRUE(outcome.has_value());
    EXPECT_EQ(outcome->outcome, Outcome::Unreached);
    EXPECT_EQ(outcome->detail, "connections are stopping");
    EXPECT_EQ(node.accepted(), 0U);
}

// The page asks for it before the plan would dial anything.
TEST_F(ConnectionsTest, AddressAskedForIsDialedBeforeTheCandidatesCome) {
    const StandInNode node(peer());
    Channel dialed(AddressDialed::name);
    Channel opened(ConnectionOpened::name);
    Channel connected(PeersConnected::name);
    const auto made = connections();

    request_dial("first", node.endpoint());

    const auto outcome = dialed.next<AddressDialed>(patience);
    const auto reached = opened.next<ConnectionOpened>(patience);

    ASSERT_TRUE(outcome.has_value());
    EXPECT_EQ(outcome->dial_id, "first");
    EXPECT_EQ(outcome->outcome, Outcome::Connected);
    ASSERT_TRUE(outcome->node_id.has_value());
    EXPECT_EQ(outcome->node_id->to_string(), peer().id().to_string());
    EXPECT_TRUE(outcome->detail.empty());
    ASSERT_TRUE(reached.has_value());
    EXPECT_EQ(reached->node_id.to_string(), peer().id().to_string());
    EXPECT_EQ(reached->endpoint, node.endpoint());
    EXPECT_EQ(texts_of(made->connected_ids()), vector<string>{peer().id().to_string()});
    EXPECT_EQ(node.asked(), (vector<string>{put_line(), key_line(peer()),
                                            "POST /data/nodes", "GET /data/seek",
                                            "GET /data/nodes"}));
}

TEST_F(ConnectionsTest, AddressAskedForIsDialedWhileItsNodeRests) {
    StandInNode node(peer());
    Channel dialed(AddressDialed::name);
    Channel connected(PeersConnected::name);
    const auto made = connections();

    post_candidates({{peer().id(), {node.endpoint()}}});
    ASSERT_TRUE(connected.next<PeersConnected>(patience).has_value());
    ASSERT_TRUE(connected.next<PeersConnected>(patience).has_value());

    node.hang_up();

    const auto left = connected.next<PeersConnected>(patience);

    ASSERT_TRUE(left.has_value());
    EXPECT_TRUE(left->node_ids.empty());

    request_dial("again", node.endpoint());

    const auto outcome = dialed.next<AddressDialed>(patience);

    ASSERT_TRUE(outcome.has_value());
    EXPECT_EQ(outcome->dial_id, "again");
    EXPECT_EQ(outcome->outcome, Outcome::Connected);
    EXPECT_EQ(node.accepted(), 2U);
}

TEST_F(ConnectionsTest, AddressOfAPeerIsAnsweredAtOnce) {
    const StandInNode node(peer());
    Channel dialed(AddressDialed::name);
    Channel connected(PeersConnected::name);
    const auto made = connections();

    post_candidates({{peer().id(), {node.endpoint()}}});
    ASSERT_TRUE(connected.next<PeersConnected>(patience).has_value());
    ASSERT_TRUE(connected.next<PeersConnected>(patience).has_value());

    request_dial("known", node.endpoint());

    const auto outcome = dialed.next<AddressDialed>(patience);

    ASSERT_TRUE(outcome.has_value());
    EXPECT_EQ(outcome->dial_id, "known");
    EXPECT_EQ(outcome->outcome, Outcome::AlreadyConnected);
    ASSERT_TRUE(outcome->node_id.has_value());
    EXPECT_EQ(outcome->node_id->to_string(), peer().id().to_string());
    sleep_for(quiet);
    EXPECT_EQ(node.accepted(), 1U);
}

// The node is connected at another endpoint, which this one was found to
// reach.
TEST_F(ConnectionsTest, PeerReachedAtAnotherAddressIsAlreadyConnected) {
    const StandInNode node(peer());
    const StandInNode same(peer());
    Channel dialed(AddressDialed::name);
    Channel connected(PeersConnected::name);
    const auto made = connections();

    post_candidates({{peer().id(), {node.endpoint()}}});
    ASSERT_TRUE(connected.next<PeersConnected>(patience).has_value());
    ASSERT_TRUE(connected.next<PeersConnected>(patience).has_value());

    request_dial("other route", same.endpoint());

    const auto outcome = dialed.next<AddressDialed>(patience);

    ASSERT_TRUE(outcome.has_value());
    EXPECT_EQ(outcome->outcome, Outcome::AlreadyConnected);
    ASSERT_TRUE(outcome->node_id.has_value());
    EXPECT_EQ(outcome->node_id->to_string(), peer().id().to_string());
    EXPECT_EQ(same.accepted(), 1U);
    EXPECT_EQ(texts_of(made->connected_ids()), vector<string>{peer().id().to_string()});
}

TEST_F(ConnectionsTest, OwnAddressAskedForIsThisNode) {
    const StandInNode node(this_node());
    Channel dialed(AddressDialed::name);
    Channel opened(ConnectionOpened::name);
    const auto made = connections();

    request_dial("own", node.endpoint());

    const auto outcome = dialed.next<AddressDialed>(patience);

    ASSERT_TRUE(outcome.has_value());
    EXPECT_EQ(outcome->dial_id, "own");
    EXPECT_EQ(outcome->outcome, Outcome::ThisNode);
    ASSERT_TRUE(outcome->node_id.has_value());
    EXPECT_EQ(outcome->node_id->to_string(), this_node().id().to_string());
    EXPECT_FALSE(opened.next<ConnectionOpened>(quiet).has_value());
    EXPECT_TRUE(made->connected_ids().empty());
}

// Nothing is remembered of an address where no node was reached.
TEST_F(ConnectionsTest, AddressAskedForWhereNothingAnswersIsUnreached) {
    const auto refused = refusing();
    const auto unanswered = endpoint_of(refused->local_address());
    Channel dialed(AddressDialed::name);
    Channel failed(ConnectionFailed::name);
    const auto made = connections();

    request_dial("nothing", unanswered);

    const auto outcome = dialed.next<AddressDialed>(patience);

    ASSERT_TRUE(outcome.has_value());
    EXPECT_EQ(outcome->dial_id, "nothing");
    EXPECT_EQ(outcome->outcome, Outcome::Unreached);
    EXPECT_FALSE(outcome->node_id.has_value());
    EXPECT_FALSE(outcome->detail.empty());
    EXPECT_FALSE(failed.next<ConnectionFailed>(quiet).has_value());
}

TEST_F(ConnectionsTest, AddressAskedForThatIsNotHttpIsUnreached) {
    Channel dialed(AddressDialed::name);
    const auto made = connections();

    request_dial("ftp", "ftp://example");

    const auto outcome = dialed.next<AddressDialed>(patience);

    ASSERT_TRUE(outcome.has_value());
    EXPECT_EQ(outcome->outcome, Outcome::Unreached);
    EXPECT_FALSE(outcome->node_id.has_value());
    EXPECT_EQ(outcome->detail, "ftp://example is not an http endpoint");
}

TEST(AddressDialedTest, OutcomesAreNamedAsThePythonNodeNamesThem) {
    AddressDialed dialed;

    EXPECT_EQ(dialed.outcome_name(), "unreached");
    dialed.outcome = Outcome::Connected;
    EXPECT_EQ(dialed.outcome_name(), "connected");
    dialed.outcome = Outcome::AlreadyConnected;
    EXPECT_EQ(dialed.outcome_name(), "already_connected");
    dialed.outcome = Outcome::ThisNode;
    EXPECT_EQ(dialed.outcome_name(), "this_node");
}

TEST(AddressDialedTest, TextNamesTheDialItsOutcomeAndWhy) {
    const AddressDialed dialed{"id", Outcome::Unreached, nullopt, "refused"};

    EXPECT_EQ(string(dialed), "dial id unreached: refused");
    EXPECT_EQ(string(DialRequested{"id", other_endpoint}),
              string("dial id of ") + other_endpoint);
}

// NOLINTEND(bugprone-unchecked-optional-access)
