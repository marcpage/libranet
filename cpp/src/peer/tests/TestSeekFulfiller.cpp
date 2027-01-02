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
#include <system_error>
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
#include "logger/Logger.hpp"
#include "net/Address.hpp"
#include "net/ISocket.hpp"
#include "peer/PeerConnection.hpp"
#include "peer/PeerSession.hpp"
#include "peer/SeekFulfiller.hpp"
#include "peer/tests/Fixtures.hpp"
#include "protocol/SearchResults.hpp"
#include "protocol/SeekList.hpp"
#include "storage/HashPrefix.hpp"
#include "storage/Identifier.hpp"
#include "storage/ShunnedContent.hpp"
#include "storage/Zlib.hpp"
#include "storage/tests/Fixtures.hpp"
#include "types/Converter.hpp"

using fixtures::KeepingOutput;
using fixtures::MemorySource;
using fixtures::parsed;
using fixtures::read_request;
using fixtures::ScratchDirectory;
using http::Request;
using http::Response;
using http::ResponseCode;
using identity::KnownKeys;
using identity::MessageSigner;
using identity::MessageVerifier;
using identity::NodeIdentity;
using logger::Logger;
using net::Address;
using net::ISocket;
using peer::PeerConnection;
using peer::PeerSession;
using peer::SeekFulfiller;
using protocol::SearchResults;
using protocol::SeekList;
using std::any_of;
using std::back_inserter;
using std::copy_if;
using std::exception;
using std::invalid_argument;
using std::make_shared;
using std::make_unique;
using std::mutex;
using std::nullopt;
using std::optional;
using std::scoped_lock;
using std::shared_ptr;
using std::size_t;
using std::string;
using std::string_view;
using std::system_error;
using std::thread;
using std::to_string;
using std::transform;
using std::vector;
using std::chrono::milliseconds;
using std::chrono::seconds;
using storage::HashPrefix;
using storage::Identifier;
using storage::ShunnedContent;
using storage::Zlib;
using testing::Test;
using types::Converter;
using namespace std::chrono_literals;

namespace {

using Status = ResponseCode::Status;

// How long a node waits, at most, for this node to send something, so that
// a test fails rather than waits forever when it does not come.
constexpr auto patience = seconds(10);

// How large a list or an answer the tests read may be once decompressed.
constexpr size_t decompressed_limit = 4'194'304;

// The prefix the peers search for, and the leading digits of a hash that
// matches it and of one that does not. No key the tests make is likely to
// match it: one in 2^24 shares as many bits.
constexpr auto searched = "abcdef";
constexpr auto matching_digits = "abcdef";
constexpr auto other_digits = "123456";

// An answer of status with the body, and its length.
Response answer(Status status, string body = "") {
    Response made;

    made.set_status_code(status);
    made.headers().set("Content-Length", to_string(body.size()));
    made.set_body(std::move(body));
    return made;
}

// The request's method and target.
string line_of(const Request& request) {
    return string(request.method()) + " " + string(request.uri());
}

// The id of content whose hash begins with digits and ends with number,
// with zeros between. The tests' store need not hold the content a hash is
// of.
Identifier id_of(string_view digits, int number) {
    constexpr size_t hash_digits = 64;
    const auto last = to_string(number);
    const string zeros(hash_digits - digits.size() - last.size(), '0');

    return {"sha256", string(digits) + zeros + last};
}

// The identifiers named in the body of a post naming what matches a search.
vector<string> named_in(const Request& post) {
    const auto results = SearchResults::from_body(post.body(), decompressed_limit).results();
    vector<string> named;

    transform(results.begin(), results.end(), back_inserter(named),
              [](const Identifier& identifier) { return identifier.to_string(); });
    return named;
}

// A node on the loopback address that takes one connection, and answers each
// request on it, on a thread of its own, until the connection closes: a get
// of its seek list with the list it seeks then, a put with 201 Created, a
// post with 202 Accepted, and any other with 404 Not Found, each signed by
// signer, unless there is none. It keeps each request it is sent.
class StandInNode {
public:
    explicit StandInNode(optional<MessageSigner> signer);
    ~StandInNode();

    [[nodiscard]] Address address() const;
    // It seeks what list names, from now.
    void seeks(const SeekList& list);
    // As seeks(), sending the list compressed though it would fit as it is.
    void seeks_compressed(const SeekList& list);
    // It answers a get of its seek list with status, and no list, from now.
    void answers_seek_with(Status status);
    // The method and target of each request it has been sent, in order.
    [[nodiscard]] vector<string> asked() const;
    // The requests it has been sent, in order.
    [[nodiscard]] vector<Request> requests() const;
    // Those it has been sent of method.
    [[nodiscard]] vector<Request> requests_of(string_view method) const;

    StandInNode(const StandInNode&) = delete;
    StandInNode& operator=(const StandInNode&) = delete;
    StandInNode(StandInNode&&) = delete;
    StandInNode& operator=(StandInNode&&) = delete;

private:
    ISocket::Ptr m_listener;
    optional<MessageSigner> m_signer;
    mutable mutex m_mutex;
    Response m_seek_answer;     // Guarded by m_mutex
    vector<Request> m_requests; // Guarded by m_mutex
    thread m_thread;

    [[nodiscard]] Response _answer_to(Request request);
};

StandInNode::StandInNode(optional<MessageSigner> signer)
    : m_listener(ISocket::bind(Address("127.0.0.1", 0)))
    , m_signer(std::move(signer))
    , m_seek_answer(answer(Status::Ok, SeekList().body().text)) {
    m_listener->listen(1);
    m_thread = thread([this] {
        try {
            const auto connection = m_listener->accept();

            connection->set_receive_timeout(patience);

            while (const auto text = read_request(*connection)) {
                connection->send_all(_answer_to(parsed(*text)).to_string());
            }
            // This node may end the connection while answers are on their
            // way, as a session does once one fails its check.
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

void StandInNode::seeks(const SeekList& list) {
    const scoped_lock lock(m_mutex);

    m_seek_answer = answer(Status::Ok, list.body().text);
}

void StandInNode::seeks_compressed(const SeekList& list) {
    const auto compressed = Zlib::compress(Converter::bytes_of(list.body().text), Zlib::max_level);
    const scoped_lock lock(m_mutex);

    m_seek_answer = answer(Status::Ok, Converter::text_of(compressed));
}

void StandInNode::answers_seek_with(Status status) {
    const scoped_lock lock(m_mutex);

    m_seek_answer = answer(status);
}

vector<string> StandInNode::asked() const {
    const auto sent = requests();
    vector<string> lines;

    transform(sent.begin(), sent.end(), back_inserter(lines), &line_of);
    return lines;
}

vector<Request> StandInNode::requests() const {
    const scoped_lock lock(m_mutex);

    return m_requests;
}

vector<Request> StandInNode::requests_of(string_view method) const {
    const auto sent = requests();
    vector<Request> found;

    copy_if(sent.begin(), sent.end(), back_inserter(found),
            [method](const Request& request) { return request.method() == method; });
    return found;
}

// The answer to request, which is kept, signed unless there is no signer.
Response StandInNode::_answer_to(Request request) {
    const scoped_lock lock(m_mutex);
    const auto& method = request.method();
    auto given = answer(Status::NotFound);

    if ("GET /data/seek" == line_of(request)) {
        given = m_seek_answer;
    } else if ("PUT" == method) {
        given = answer(Status::Created);
    } else if ("POST" == method) {
        given = answer(Status::Accepted);
    }

    if (m_signer) {
        m_signer->sign(given);
    }

    m_requests.push_back(std::move(request));
    return given;
}

// Each test has this node, and two peers it may have sessions with, each
// with a key of its own, and a store that holds their keys and the content
// this node holds. Time passes only when a test says, and what is logged is
// kept.
class SeekFulfillerTest : public Test {
protected:
    SeekFulfillerTest()
        : m_store(make_shared<MemorySource>())
        , m_this_node(m_directory.path() / "this-node.pem", *m_store)
        , m_first(m_directory.path() / "first.pem", *m_store)
        , m_second(m_directory.path() / "second.pem", *m_store)
        , m_lines(make_shared<vector<string>>()) {}

    void SetUp() override {
        Logger::remove_all_outputs();
        Logger::add_output(make_unique<KeepingOutput>(m_lines));
        Logger::reset_levels(Logger::Level::Info);
    }

    void TearDown() override {
        Logger::remove_all_outputs();
    }

    // A fulfiller of what this node holds, with settings, at the tests' time.
    [[nodiscard]] shared_ptr<SeekFulfiller>
    fulfiller(const SeekFulfiller::Settings& settings = {}) const {
        return make_shared<SeekFulfiller>(m_store, settings, [this] { return m_now; });
    }

    // A session with the first peer, or the second, at address.
    [[nodiscard]] shared_ptr<PeerSession> first_at(const Address& address) const {
        return _session_with(m_first.id(), address);
    }

    [[nodiscard]] shared_ptr<PeerSession> second_at(const Address& address) const {
        return _session_with(m_second.id(), address);
    }

    [[nodiscard]] MessageSigner first_signer() const {
        return MessageSigner(m_first);
    }

    [[nodiscard]] MessageSigner second_signer() const {
        return MessageSigner(m_second);
    }

    // This node holds body, as the content identifier names.
    void hold(const Identifier& identifier, string_view body = "content") const {
        m_store->put(identifier, Converter::bytes_of(body));
    }

    // Whether request was signed by this node, with its key.
    [[nodiscard]] bool signed_by_this_node(const Request& request) const {
        const auto signer =
            MessageVerifier(make_shared<KnownKeys>(m_store), {}).verify(request);

        return signer && signer->verified
               && signer->node_id == m_this_node.id();
    }

    void advance(milliseconds elapsed) {
        m_now += elapsed;
    }

    // Whether a line was logged that holds text.
    [[nodiscard]] bool logged(string_view text) const {
        return any_of(m_lines->begin(), m_lines->end(), [text](const string& line) {
            return string::npos != line.find(text);
        });
    }

private:
    ScratchDirectory m_directory;
    shared_ptr<MemorySource> m_store;
    NodeIdentity m_this_node;
    NodeIdentity m_first;
    NodeIdentity m_second;
    shared_ptr<vector<string>> m_lines;
    SeekFulfiller::Clock::time_point m_now;

    [[nodiscard]] shared_ptr<PeerSession> _session_with(const Identifier& node_id,
                                                        const Address& address) const {
        return make_shared<PeerSession>(
            make_unique<PeerConnection>(address, PeerConnection::Limits{}), node_id,
            MessageSigner(m_this_node), MessageVerifier(make_shared<KnownKeys>(m_store), {}));
    }
};

// The data entries of a seek list, and its search entries.
SeekList seeking(vector<Identifier> data, const vector<string>& search = {}) {
    vector<HashPrefix> prefixes;

    transform(search.begin(), search.end(), back_inserter(prefixes), &HashPrefix::parse);
    return {std::move(data), std::move(prefixes)};
}

} // namespace

TEST_F(SeekFulfillerTest, HeldDataEntriesArePutInTheirOrder) {
    const auto first = id_of(other_digits, 1);
    const auto lacked = id_of(other_digits, 2);
    const auto second = id_of(other_digits, 3);

    hold(first, "first");
    hold(second, "second");

    const StandInNode node(first_signer());
    const auto session = first_at(node.address());

    fulfiller()->fulfill(*session, seeking({second, lacked, first}));

    const auto puts = node.requests_of("PUT");

    ASSERT_EQ(puts.size(), 2U);
    EXPECT_EQ(puts.at(0).uri(), "/data/" + second.to_string());
    EXPECT_EQ(puts.at(0).body(), "second");
    EXPECT_EQ(puts.at(0).headers().get("Content-Type"), "application/octet-stream");
    EXPECT_TRUE(signed_by_this_node(puts.at(0)));
    EXPECT_EQ(puts.at(1).uri(), "/data/" + first.to_string());
    EXPECT_EQ(puts.at(1).body(), "first");
}

TEST_F(SeekFulfillerTest, EntryListedTwiceIsPutOnce) {
    const auto held = id_of(other_digits, 1);

    hold(held);

    const StandInNode node(first_signer());
    const auto session = first_at(node.address());

    fulfiller()->fulfill(*session, seeking({held, held}));

    EXPECT_EQ(node.requests_of("PUT").size(), 1U);
}

// Each run holds no more than one, and every one is put.
TEST_F(SeekFulfillerTest, EachHeldIsPutWhateverThePipelineDepth) {
    SeekFulfiller::Settings settings;
    vector<Identifier> held;

    settings.pipeline_depth = 1;

    for (int number = 0; number < 3; ++number) {
        held.push_back(id_of(other_digits, number));
        hold(held.back());
    }

    const StandInNode node(first_signer());
    const auto session = first_at(node.address());

    fulfiller(settings)->fulfill(*session, seeking(held));

    EXPECT_EQ(node.requests_of("PUT").size(), 3U);
}

TEST_F(SeekFulfillerTest, SearchEntryIsAnsweredWithWhatMatchesBestFirst) {
    const auto close = id_of("abcdef0", 1);
    const auto closer = id_of("abcdef1", 1);
    const auto far = id_of(other_digits, 1);

    hold(close);
    hold(closer);
    hold(far);

    const StandInNode node(first_signer());
    const auto session = first_at(node.address());

    fulfiller()->fulfill(*session, seeking({}, {"abcdef1"}));

    const auto posts = node.requests_of("POST");

    ASSERT_EQ(posts.size(), 1U);
    EXPECT_EQ(posts.at(0).uri(), "/data/search/abcdef1");
    EXPECT_EQ(posts.at(0).headers().get("Content-Type"), "application/json");
    EXPECT_TRUE(signed_by_this_node(posts.at(0)));
    EXPECT_EQ(named_in(posts.at(0)),
              (vector<string>{closer.to_string(), close.to_string()}));
}

// Content the node shunned is not named to a peer (HttpApi §5.5).
TEST_F(SeekFulfillerTest, ShunnedMatchIsNotNamed) {
    const auto kept = id_of(matching_digits, 1);
    const auto shunned = id_of(matching_digits, 2);
    SeekFulfiller::Settings settings;

    hold(kept);
    hold(shunned);
    settings.shunned = make_shared<ShunnedContent>(vector{shunned});

    const StandInNode node(first_signer());
    const auto session = first_at(node.address());

    fulfiller(settings)->fulfill(*session, seeking({}, {searched}));

    const auto posts = node.requests_of("POST");

    ASSERT_EQ(posts.size(), 1U);
    EXPECT_EQ(named_in(posts.at(0)), (vector<string>{kept.to_string()}));
}

TEST_F(SeekFulfillerTest, SearchEntryNothingMatchesIsPostedNothing) {
    hold(id_of(other_digits, 1));

    const StandInNode node(first_signer());
    const auto session = first_at(node.address());

    fulfiller()->fulfill(*session, seeking({}, {searched}));

    EXPECT_TRUE(node.asked().empty());
}

// What is named once is not named again while the entry stays listed;
// what this node comes to hold since is.
TEST_F(SeekFulfillerTest, EachMatchIsNamedOnceWhileTheEntryIsListed) {
    const auto earlier = id_of(matching_digits, 1);
    const auto later = id_of(matching_digits, 2);
    const auto list = seeking({}, {searched});
    const auto fulfilling = fulfiller();
    StandInNode node(first_signer());
    const auto session = first_at(node.address());

    hold(earlier);
    node.seeks(list);
    fulfilling->fulfill(*session, list);
    advance(SeekFulfiller::Settings::default_refresh_ms);
    EXPECT_EQ(fulfilling->refresh({session}), 1U);
    hold(later);
    advance(SeekFulfiller::Settings::default_refresh_ms);
    EXPECT_EQ(fulfilling->refresh({session}), 1U);

    const auto posts = node.requests_of("POST");

    ASSERT_EQ(posts.size(), 2U);
    EXPECT_EQ(named_in(posts.at(0)), vector<string>{earlier.to_string()});
    EXPECT_EQ(named_in(posts.at(1)), vector<string>{later.to_string()});
}

TEST_F(SeekFulfillerTest, EntryListedAgainIsNamedAgain) {
    const auto held = id_of(matching_digits, 1);
    const auto list = seeking({}, {searched});
    const auto fulfilling = fulfiller();
    StandInNode node(first_signer());
    const auto session = first_at(node.address());

    hold(held);
    fulfilling->fulfill(*session, list);
    node.seeks(SeekList());
    advance(SeekFulfiller::Settings::default_refresh_ms);
    EXPECT_EQ(fulfilling->refresh({session}), 1U);
    node.seeks(list);
    advance(SeekFulfiller::Settings::default_refresh_ms);
    EXPECT_EQ(fulfilling->refresh({session}), 1U);

    const auto posts = node.requests_of("POST");

    ASSERT_EQ(posts.size(), 2U);
    EXPECT_EQ(named_in(posts.at(1)), vector<string>{held.to_string()});
}

// The peer seeks what was just put to it by its id, and by a prefix it
// matches; it is not named, as it was put.
TEST_F(SeekFulfillerTest, WhatWasPushedIsNotNamed) {
    const auto pushed = id_of(matching_digits, 1);
    const auto other = id_of(matching_digits, 2);

    hold(pushed);
    hold(other);

    const StandInNode node(first_signer());
    const auto session = first_at(node.address());

    fulfiller()->fulfill(*session, seeking({pushed}, {searched}));

    const auto posts = node.requests_of("POST");

    EXPECT_EQ(node.requests_of("PUT").size(), 1U);
    ASSERT_EQ(posts.size(), 1U);
    EXPECT_EQ(named_in(posts.at(0)), vector<string>{other.to_string()});
}

// The peer still lists what was put to it, as it has not derived its list
// again yet; it is not put again on the same connection.
TEST_F(SeekFulfillerTest, WhatWasPushedIsNotPushedAgain) {
    const auto held = id_of(other_digits, 1);
    const auto list = seeking({held});
    const auto fulfilling = fulfiller();
    StandInNode node(first_signer());
    const auto session = first_at(node.address());

    hold(held);
    node.seeks(list);
    fulfilling->fulfill(*session, list);
    advance(SeekFulfiller::Settings::default_refresh_ms);
    EXPECT_EQ(fulfilling->refresh({session}), 1U);
    EXPECT_EQ(node.asked(), (vector<string>{"PUT /data/" + held.to_string(),
                                            "GET /data/seek"}));
}

// A new connection to the node is a new first contact, and what was put and
// named on the one before is put and named again.
TEST_F(SeekFulfillerTest, NewConnectionStartsAfresh) {
    const auto held = id_of(matching_digits, 1);
    const auto list = seeking({held}, {searched});
    const auto fulfilling = fulfiller();
    const StandInNode before(first_signer());
    const StandInNode after(first_signer());

    hold(held);
    fulfilling->fulfill(*first_at(before.address()), list);
    fulfilling->fulfill(*first_at(after.address()), list);

    EXPECT_EQ(after.asked(), before.asked());
    EXPECT_EQ(after.requests_of("PUT").size(), 1U);
}

TEST_F(SeekFulfillerTest, ListIsReadAgainOnlyOnceDue) {
    const auto fulfilling = fulfiller();
    const StandInNode node(first_signer());
    const auto session = first_at(node.address());

    fulfilling->fulfill(*session, SeekList());
    advance(SeekFulfiller::Settings::default_refresh_ms - 1ms);
    EXPECT_EQ(fulfilling->refresh({session}), 0U);
    EXPECT_TRUE(node.asked().empty());
    advance(1ms);
    EXPECT_EQ(fulfilling->refresh({session}), 1U);
    EXPECT_EQ(fulfilling->refresh({session}), 0U);
    EXPECT_EQ(node.asked(), vector<string>{"GET /data/seek"});
}

// A session whose list was not read at first contact is read at once.
TEST_F(SeekFulfillerTest, ListNeverReadIsReadAtOnce) {
    const auto held = id_of(other_digits, 1);
    StandInNode node(first_signer());
    const auto session = first_at(node.address());

    hold(held);
    node.seeks(seeking({held}));

    EXPECT_EQ(fulfiller()->refresh({session}), 1U);
    EXPECT_EQ(node.asked(), (vector<string>{"GET /data/seek",
                                            "PUT /data/" + held.to_string()}));
}

TEST_F(SeekFulfillerTest, EachPeersListIsRead) {
    const auto first_held = id_of(other_digits, 1);
    const auto second_held = id_of(other_digits, 2);
    StandInNode first(first_signer());
    StandInNode second(second_signer());

    hold(first_held);
    hold(second_held);
    first.seeks(seeking({first_held}));
    second.seeks(seeking({second_held}));

    EXPECT_EQ(fulfiller()->refresh({first_at(first.address()), second_at(second.address())}), 2U);
    EXPECT_EQ(first.requests_of("PUT").size(), 1U);
    EXPECT_EQ(first.requests_of("PUT").at(0).uri(), "/data/" + first_held.to_string());
    EXPECT_EQ(second.requests_of("PUT").size(), 1U);
    EXPECT_EQ(second.requests_of("PUT").at(0).uri(), "/data/" + second_held.to_string());
}

// Once its list is due, what was put to a node no session is open to is let
// go, as its connection has ended, and it is put again on the next.
TEST_F(SeekFulfillerTest, NodeNoLongerConnectedIsLetGo) {
    const auto held = id_of(other_digits, 1);
    const auto list = seeking({held});
    const auto fulfilling = fulfiller();
    StandInNode node(first_signer());
    const auto session = first_at(node.address());

    hold(held);
    node.seeks(list);
    fulfilling->fulfill(*session, list);
    advance(SeekFulfiller::Settings::default_refresh_ms);
    EXPECT_EQ(fulfilling->refresh({}), 0U);
    EXPECT_EQ(fulfilling->refresh({session}), 1U);
    EXPECT_EQ(node.requests_of("PUT").size(), 2U);
}

TEST_F(SeekFulfillerTest, SessionsClosedOrMissingAreNotRead) {
    const StandInNode node(first_signer());
    const auto closed = first_at(node.address());

    closed->close();

    EXPECT_EQ(fulfiller()->refresh({nullptr, closed}), 0U);
    EXPECT_TRUE(node.asked().empty());
}

// The peer answers without its list for now; nothing is put or named, and
// what was named is still named.
TEST_F(SeekFulfillerTest, ListNotSentIsNotCounted) {
    const auto held = id_of(matching_digits, 1);
    const auto list = seeking({}, {searched});
    const auto fulfilling = fulfiller();
    StandInNode node(first_signer());
    const auto session = first_at(node.address());

    hold(held);
    fulfilling->fulfill(*session, list);
    node.answers_seek_with(Status::ServiceUnavailable);
    advance(SeekFulfiller::Settings::default_refresh_ms);
    EXPECT_EQ(fulfilling->refresh({session}), 0U);
    node.seeks(list);
    advance(SeekFulfiller::Settings::default_refresh_ms);
    EXPECT_EQ(fulfilling->refresh({session}), 1U);
    EXPECT_EQ(node.requests_of("POST").size(), 1U);
    EXPECT_TRUE(session->is_open());
}

TEST_F(SeekFulfillerTest, ListThatCannotBeReadIsNotCounted) {
    StandInNode node(first_signer());
    const auto session = first_at(node.address());

    node.answers_seek_with(Status::Ok);

    EXPECT_EQ(fulfiller()->refresh({session}), 0U);
    EXPECT_EQ(node.asked(), vector<string>{"GET /data/seek"});
    EXPECT_TRUE(session->is_open());
}

// A list sent compressed is read only if it decompresses to no more than
// the fulfiller takes.
TEST_F(SeekFulfillerTest, ListTooLargeOnceDecompressedIsNotCounted) {
    constexpr size_t max_decompressed_list_bytes = 16;
    const auto held = id_of(other_digits, 1);
    StandInNode node(first_signer());
    const auto session = first_at(node.address());
    SeekFulfiller::Settings settings;

    settings.max_decompressed_list_bytes = max_decompressed_list_bytes;
    hold(held);
    node.seeks_compressed(seeking({held}));

    EXPECT_EQ(fulfiller(settings)->refresh({session}), 0U);
    EXPECT_EQ(fulfiller()->refresh({session}), 1U);
    EXPECT_EQ(node.asked(), (vector<string>{"GET /data/seek", "GET /data/seek",
                                            "PUT /data/" + held.to_string()}));
}

TEST_F(SeekFulfillerTest, SeekListInAnAnswerIsGiven) {
    const auto sought = id_of(other_digits, 1);
    const StandInNode node(first_signer());
    const auto session = first_at(node.address());
    const auto list = seeking({sought}, {searched});
    const auto given = fulfiller()->seek_list_in(answer(Status::Ok, list.body().text), *session);

    ASSERT_TRUE(given.has_value());
    // ASSERT_TRUE has checked that it holds one, which the check does not
    // follow.
    // NOLINTNEXTLINE(bugprone-unchecked-optional-access)
    EXPECT_EQ(given->body().text, list.body().text);
}

TEST_F(SeekFulfillerTest, AnswerWithNoSeekListThatCanBeReadGivesNone) {
    const StandInNode node(first_signer());
    const auto session = first_at(node.address());
    const auto text = seeking({id_of(other_digits, 1)}).body().text;
    const auto fulfilling = fulfiller();

    EXPECT_FALSE(fulfilling->seek_list_in(answer(Status::NotFound, text), *session).has_value());
    EXPECT_FALSE(
        fulfilling->seek_list_in(answer(Status::Ok, "not a list"), *session).has_value());
}

// The answer is not signed, so the session ends, and the read is logged as
// having failed.
TEST_F(SeekFulfillerTest, ReadThatFailsIsLoggedAndNotCounted) {
    const StandInNode node(nullopt);
    const auto session = first_at(node.address());

    EXPECT_EQ(fulfiller()->refresh({session}), 0U);
    EXPECT_TRUE(logged("Could not fulfill the seek list of"));
    EXPECT_FALSE(session->is_open());
}

TEST_F(SeekFulfillerTest, FulfillThrowsWhatTheSessionThrows) {
    const auto held = id_of(other_digits, 1);
    const StandInNode node(nullopt);
    const auto session = first_at(node.address());

    hold(held);

    EXPECT_THROW(fulfiller()->fulfill(*session, seeking({held})), PeerSession::Unauthenticated);
}

TEST_F(SeekFulfillerTest, PipelineDepthIsGiven) {
    SeekFulfiller::Settings settings;

    settings.pipeline_depth = 3;

    EXPECT_EQ(fulfiller(settings)->pipeline_depth(), 3U);
}

TEST_F(SeekFulfillerTest, ListBytesIsGiven) {
    constexpr size_t max_decompressed_list_bytes = 1'000;
    SeekFulfiller::Settings settings;

    settings.max_decompressed_list_bytes = max_decompressed_list_bytes;

    EXPECT_EQ(fulfiller(settings)->max_decompressed_list_bytes(), max_decompressed_list_bytes);
}

TEST_F(SeekFulfillerTest, SettingsThatCannotBeWorkedWithAreRefused) {
    SeekFulfiller::Settings no_refresh;
    SeekFulfiller::Settings no_depth;

    no_refresh.refresh_ms = 0ms;
    no_depth.pipeline_depth = 0;

    EXPECT_THROW((void)fulfiller(no_refresh), invalid_argument);
    EXPECT_THROW((void)fulfiller(no_depth), invalid_argument);
}

TEST_F(SeekFulfillerTest, NeedsAStore) {
    EXPECT_THROW((void)SeekFulfiller(nullptr, {}), invalid_argument);
}

TEST_F(SeekFulfillerTest, NeedsTheTime) {
    EXPECT_THROW((void)SeekFulfiller(make_shared<MemorySource>(), {}, nullptr),
                 invalid_argument);
}
