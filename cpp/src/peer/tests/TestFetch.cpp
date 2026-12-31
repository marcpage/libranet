#include <gtest/gtest.h>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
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
#include <vector>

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
#include "peer/DataPath.hpp"
#include "peer/Fetch.hpp"
#include "peer/PeerConnection.hpp"
#include "peer/PeerSession.hpp"
#include "peer/tests/Fixtures.hpp"
#include "storage/DataStored.hpp"
#include "storage/Identifier.hpp"
#include "storage/Zlib.hpp"
#include "storage/tests/Fixtures.hpp"
#include "types/Converter.hpp"

using fixtures::is_logged_by;
using fixtures::MemorySource;
using fixtures::read_request;
using fixtures::ScratchDirectory;
using fixtures::texts_of;
using http::Response;
using http::ResponseCode;
using identity::KnownKeys;
using identity::MessageSigner;
using identity::MessageVerifier;
using identity::NodeIdentity;
using msg::Channel;
using net::Address;
using net::ISocket;
using peer::DataPath;
using peer::Fetch;
using peer::PeerConnection;
using peer::PeerSession;
using std::async;
using std::atomic;
using std::condition_variable;
using std::exception;
using std::future_status;
using std::invalid_argument;
using std::launch;
using std::make_shared;
using std::make_unique;
using std::mutex;
using std::nullopt;
using std::optional;
using std::promise;
using std::scoped_lock;
using std::shared_future;
using std::shared_ptr;
using std::size_t;
using std::string;
using std::string_view;
using std::system_error;
using std::thread;
using std::to_string;
using std::unique_lock;
using std::unique_ptr;
using std::vector;
using std::chrono::minutes;
using std::chrono::seconds;
using std::this_thread::sleep_for;
using storage::DataStored;
using storage::Identifier;
using storage::Zlib;
using testing::Test;
using types::Converter;

// The tests only take DataStored, which Fetch posts from another file, so
// nothing here would make its message's virtual to_string(), which next<>()
// casts to.
template class msg::Message<DataStored>;

namespace {

using Clock = Fetch::Clock;
using Milliseconds = Fetch::Milliseconds;
using Outcome = Fetch::Outcome;
using Session = Fetch::Session;
using Status = ResponseCode::Status;

// How long a test waits, at most, for another thread, so that it fails
// rather than waits forever when what it waits for does not come.
constexpr auto patience = seconds(10);

// What a peer holds, and the node asking for it does not.
constexpr string_view content_text = "Content only a peer holds";

// What a node does as it answers each request, before its answer is sent.
using Answering = std::function<void()>;

// How a node sends an answer, given as text.
using Sending = std::function<void(ISocket& connection, const string& answer)>;

// A node on the loopback address that takes one connection, and answers each
// request on it in turn, on a thread of its own, until the connection
// closes. It keeps the line of each request it was sent.
class StandInNode {
public:
    // Answers each request with answer, the text of a response, once
    // answering, if given, has run, sending it as sending does, if given.
    explicit StandInNode(string answer, Answering answering = nullptr,
                         Sending sending = nullptr);
    ~StandInNode();

    [[nodiscard]] Address address() const;
    // The line of each request it has been sent, the first first.
    [[nodiscard]] vector<string> requests() const;
    [[nodiscard]] size_t asked() const;
    // Whether it has been sent count requests, waiting for them at most
    // patience.
    [[nodiscard]] bool is_asked(size_t count) const;

    StandInNode(const StandInNode&) = delete;
    StandInNode& operator=(const StandInNode&) = delete;
    StandInNode(StandInNode&&) = delete;
    StandInNode& operator=(StandInNode&&) = delete;

private:
    ISocket::Ptr m_listener;
    string m_answer;
    Answering m_answering;
    Sending m_sending;
    mutable mutex m_mutex;
    mutable condition_variable m_asked_more;
    vector<string> m_requests; // Guarded by m_mutex
    thread m_thread;

    void _answer_all();
    void _keep(const string& request);
};

StandInNode::StandInNode(string answer, Answering answering, Sending sending)
    : m_listener(ISocket::bind(Address("127.0.0.1", 0)))
    , m_answer(std::move(answer))
    , m_answering(std::move(answering))
    , m_sending(std::move(sending)) {
    m_listener->listen(1);
    m_thread = thread([this] { _answer_all(); });
}

StandInNode::~StandInNode() {
    m_thread.join();
}

Address StandInNode::address() const {
    return m_listener->local_address();
}

vector<string> StandInNode::requests() const {
    const scoped_lock lock(m_mutex);

    return m_requests;
}

size_t StandInNode::asked() const {
    return requests().size();
}

bool StandInNode::is_asked(size_t count) const {
    unique_lock lock(m_mutex);

    const auto has_all = [this, count] { return m_requests.size() >= count; };

    return m_asked_more.wait_for(lock, patience, has_all);
}

void StandInNode::_answer_all() {
    try {
        const auto connection = m_listener->accept();

        connection->set_receive_timeout(patience);

        while (const auto request = read_request(*connection)) {
            _keep(*request);

            if (m_answering) {
                m_answering();
            }

            if (m_sending) {
                m_sending(*connection, m_answer);
            } else {
                connection->send_all(m_answer);
            }
        }
        // The node asking may end the connection while answers are on their
        // way, as a session does once one fails its check.
        // NOLINTNEXTLINE(bugprone-empty-catch)
    } catch (const system_error&) {
    } catch (const exception& error) {
        ADD_FAILURE() << "The node failed to answer: " << error.what();
    }
}

void StandInNode::_keep(const string& request) {
    {
        const scoped_lock lock(m_mutex);

        m_requests.push_back(request.substr(0, request.find("\r\n")));
    }

    m_asked_more.notify_all();
}

// A clock that stands still until a test, or a node it stands in for, moves
// it on. Any thread may read it or move it.
class StillClock {
public:
    [[nodiscard]] Fetch::ClockFunction function() const;
    void advance(Milliseconds elapsed);

private:
    Clock::time_point m_start{Clock::now()};
    atomic<Milliseconds::rep> m_elapsed{0};
};

Fetch::ClockFunction StillClock::function() const {
    return [this] { return m_start + Milliseconds(m_elapsed.load()); };
}

void StillClock::advance(Milliseconds elapsed) {
    m_elapsed += elapsed.count();
}

// The sessions a test has connected.
class Connected {
public:
    explicit Connected(vector<Session> sessions = {});

    [[nodiscard]] Fetch::Peers peers();

private:
    mutex m_mutex;
    vector<Session> m_sessions; // Guarded by m_mutex
};

Connected::Connected(vector<Session> sessions)
    : m_sessions(std::move(sessions)) {}

Fetch::Peers Connected::peers() {
    return [this] {
        const scoped_lock lock(m_mutex);

        return m_sessions;
    };
}

// The text of an answer of status with body, and a Retry-After when one is
// given, signed by signer.
string answer(const MessageSigner& signer, Status status, const string& body = "",
              const string& retry_after = "") {
    Response made;

    made.set_status_code(status);
    made.headers().set("Content-Length", to_string(body.size()));

    if (!retry_after.empty()) {
        made.headers().set("Retry-After", retry_after);
    }

    made.set_body(body);
    signer.sign(made);
    return made.to_string();
}

// The answer of a node that holds body.
string sending(const MessageSigner& signer, string_view body) {
    return answer(signer, Status::Ok, string(body));
}

// The answer of a node that does not hold what it is asked for.
string lacking(const MessageSigner& signer) {
    return answer(signer, Status::NotFound);
}

// The answer of a node that is looking for what it is asked for, asking to
// be left for retry_after seconds.
string looking(const MessageSigner& signer, const string& retry_after) {
    return answer(signer, Status::ServiceUnavailable, "", retry_after);
}

// Moves clock on a second, as a node that takes that long to answer.
Answering taking_a_second(StillClock& clock) {
    return [&clock] { clock.advance(seconds(1)); };
}

// Sets answered.
Answering noting(atomic<bool>& answered) {
    return [&answered] { answered = true; };
}

// Waits for released to be set.
Answering waiting_for(shared_future<void> released) {
    return [released = std::move(released)] {
        EXPECT_EQ(released.wait_for(patience), future_status::ready);
    };
}

// Sends an answer in pieces, evenly over time.
Sending steadily_over(Milliseconds time) {
    return [time](ISocket& connection, const string& answer) {
        constexpr size_t pieces = 100;
        const auto piece_bytes = (answer.size() / pieces) + 1;

        for (size_t start = 0; start < answer.size(); start += piece_bytes) {
            sleep_for(time / pieces);
            connection.send_all(answer.substr(start, piece_bytes));
        }
    };
}

// Sends text, an answer, piece_bytes at a time until released is set, then the rest.
// It must be too long to be all sent before.
void trickle(ISocket& connection, const string& text, const shared_future<void>& released,
             size_t piece_bytes) {
    constexpr Milliseconds interval{5};
    const auto deadline = Clock::now() + patience;
    size_t sent = 0;

    while (released.wait_for(interval) != future_status::ready) {
        ASSERT_LT(Clock::now(), deadline);
        ASSERT_LT(sent + piece_bytes, text.size());
        connection.send_all(text.substr(sent, piece_bytes));
        sent += piece_bytes;
    }

    connection.send_all(text.substr(sent));
}

// Trickles an answer from the first count nodes asked, of those counting in
// asked, and sends it at once from the others.
Sending trickling_from_the_first(size_t count, atomic<size_t>& asked,
                                 shared_future<void> released, size_t piece_bytes) {
    return [count, &asked, released = std::move(released),
            piece_bytes](ISocket& connection, const string& answer) {
        if (asked++ < count) {
            trickle(connection, answer, released, piece_bytes);
        } else {
            connection.send_all(answer);
        }
    };
}

// The request line of a GET of identifier's content.
string get_of(const Identifier& identifier) {
    return "GET /data/" + identifier.to_string() + " HTTP/1.1";
}

// What a test fetches with but where it says otherwise: no wait for a peer
// that gave no Retry-After, nor for a pass to begin.
Fetch::Settings quick() {
    Fetch::Settings settings;

    settings.retry_after_ms = Milliseconds(0);
    settings.failed_search_hold_ms = minutes(1);
    return settings;
}

// Settings that leave a peer a minute, and wait as long for a pass to begin.
Fetch::Settings patient() {
    Fetch::Settings settings;

    settings.retry_after_ms = minutes(1);
    return settings;
}

// Settings that ask the next peer soon after one that does not answer.
Fetch::Settings eager() {
    constexpr Milliseconds soon{20};
    auto settings = quick();

    settings.next_peer_delay_ms = soon;
    return settings;
}

// Fetches identifier's content again each time it is due, while the search for it
// waits, for at most patience, and gives what came of it.
Outcome carried_on(Fetch& fetch, const Identifier& identifier) {
    const auto deadline = Clock::now() + patience;
    auto outcome = Outcome::Waiting;

    while (Outcome::Waiting == outcome && Clock::now() < deadline) {
        if (fetch.take_due().empty()) {
            sleep_for(Milliseconds(1));
        } else {
            outcome = fetch.fetch(identifier);
        }
    }

    return outcome;
}

// What comes of fetching identifier's content, carried on while it waits, as it
// may on a machine so slow that even a healthy peer is out of time.
Outcome outcome_of(Fetch& fetch, const Identifier& identifier) {
    const auto outcome = fetch.fetch(identifier);

    return Outcome::Waiting == outcome ? carried_on(fetch, identifier) : outcome;
}

// Each test has this node and three peers, each with a key of its own, a
// store that holds their public keys, and a store of what this node holds,
// which holds nothing to start with.
class FetchTest : public Test {
protected:
    FetchTest()
        : m_keys(make_shared<MemorySource>())
        , m_store(make_shared<MemorySource>())
        , m_this_node(m_directory.path() / "this-node.pem", *m_keys)
        , m_first(m_directory.path() / "first.pem", *m_keys)
        , m_second(m_directory.path() / "second.pem", *m_keys)
        , m_third(m_directory.path() / "third.pem", *m_keys) {}

    // A session with peer, at node's address.
    [[nodiscard]] Session session_with(const StandInNode& node, const NodeIdentity& peer) const {
        return make_shared<PeerSession>(
            make_unique<PeerConnection>(node.address(), PeerConnection::Limits{}), peer.id(),
            MessageSigner(m_this_node), MessageVerifier(make_shared<KnownKeys>(m_keys), {}));
    }

    // A fetch of the peers connected gives, keeping what it finds in
    // store().
    [[nodiscard]] Fetch fetch_from(Connected& connected, const Fetch::Settings& settings = quick(),
                                   Fetch::ClockFunction clock = &Clock::now) const {
        return {m_store, connected.peers(), settings, std::move(clock)};
    }

    // One more peer, with a key of its own.
    [[nodiscard]] unique_ptr<NodeIdentity> another(const string& name) const {
        return make_unique<NodeIdentity>(m_directory.path() / (name + ".pem"), *m_keys);
    }

    // Expects a fetch with settings to find content at the second peer asked
    // while the first still sends it, piece_bytes at a time.
    void expect_found_past_the_first(const string& content, size_t piece_bytes,
                                     const Fetch::Settings& settings) const {
        promise<void> release;
        atomic<size_t> asked{0};
        const auto sending_slowly = trickling_from_the_first(
            1, asked, release.get_future().share(), piece_bytes);
        const StandInNode first_peer(sending(MessageSigner(first()), content), nullptr,
                                     sending_slowly);
        const StandInNode second_peer(sending(MessageSigner(second()), content), nullptr,
                                      sending_slowly);
        Connected connected(
            {session_with(first_peer, first()), session_with(second_peer, second())});
        auto fetch = fetch_from(connected, settings);

        EXPECT_EQ(outcome_of(fetch, Identifier::of(Converter::bytes_of(content))),
                  Outcome::Found);
        EXPECT_EQ(asked, 2U);
        release.set_value();
    }

    // peer's public key, as the content its id names.
    [[nodiscard]] string key_of(const NodeIdentity& peer) const {
        const auto key = m_keys->get(peer.id());

        return key ? Converter::text_of(*key) : string();
    }

    // The text of what store() holds under identifier, if anything.
    [[nodiscard]] optional<string> held(const Identifier& identifier) const {
        const auto body = m_store->get(identifier);

        if (!body) {
            return nullopt;
        }

        return Converter::text_of(*body);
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

    [[nodiscard]] const NodeIdentity& third() const {
        return m_third;
    }

private:
    ScratchDirectory m_directory;
    shared_ptr<MemorySource> m_keys;
    shared_ptr<MemorySource> m_store;
    NodeIdentity m_this_node;
    NodeIdentity m_first;
    NodeIdentity m_second;
    NodeIdentity m_third;
};

// The identifier of content_text.
Identifier content_id() {
    return Identifier::of(Converter::bytes_of(content_text));
}

// Whether making a fetch with settings is refused.
bool refused(const Fetch::Settings& settings) {
    try {
        Connected connected;
        const Fetch fetch(make_shared<MemorySource>(), connected.peers(),
                          settings);
    } catch (const invalid_argument&) {
        return true;
    }

    return false;
}

} // namespace

// NOLINTBEGIN(bugprone-unchecked-optional-access)

TEST_F(FetchTest, ContentSentIsStoredAndPosted) {
    Channel stored(DataStored::name);
    const StandInNode peer(sending(MessageSigner(first()), content_text));
    Connected connected({session_with(peer, first())});
    auto fetch = fetch_from(connected);

    EXPECT_EQ(fetch.fetch(content_id()), Outcome::Found);
    EXPECT_EQ(held(content_id()), content_text);
    ASSERT_EQ(peer.asked(), 1U);
    EXPECT_EQ(peer.requests().at(0), get_of(content_id()));

    const auto posted = stored.next<DataStored>(patience);

    ASSERT_TRUE(posted);
    EXPECT_EQ(posted->identifier.to_string(), content_id().to_string());
    ASSERT_TRUE(posted->node);
    EXPECT_EQ(posted->node->to_string(), first().id().to_string());
    EXPECT_EQ(posted->size, content_text.size());
    EXPECT_FALSE(fetch.is_held_off(content_id()));
}

// Content sent compressed is kept as it came, so that content over 1 MiB is
// kept compressed (HighLevelDesign §4.3).
TEST_F(FetchTest, CompressedContentIsStoredAsSent) {
    const auto compressed = Converter::text_of(
        Zlib::compress(Converter::bytes_of(content_text), Zlib::balanced_level));
    Channel stored(DataStored::name);
    const StandInNode peer(sending(MessageSigner(first()), compressed));
    Connected connected({session_with(peer, first())});
    auto fetch = fetch_from(connected);

    EXPECT_EQ(fetch.fetch(content_id()), Outcome::Found);
    EXPECT_EQ(held(content_id()), compressed);

    const auto posted = stored.next<DataStored>(patience);

    ASSERT_TRUE(posted);
    EXPECT_EQ(posted->size, compressed.size());
}

// NOLINTEND(bugprone-unchecked-optional-access)

// The peer is asked in each pass, as it may have fetched the content since.
TEST_F(FetchTest, WhatIsNotTheContentIsNotStored) {
    const Channel stored(DataStored::name);
    const StandInNode peer(sending(MessageSigner(first()), "Something else"));
    Connected connected({session_with(peer, first())});
    auto fetch = fetch_from(connected);

    EXPECT_EQ(fetch.fetch(content_id()), Outcome::NotFound);
    EXPECT_FALSE(store()->has(content_id()));
    EXPECT_TRUE(stored.empty());
    EXPECT_EQ(peer.asked(), 3U);
}

// The content sought is the second peer's key, which its id names, so its id
// matches best, though the first peer is connected first.
TEST_F(FetchTest, BestMatchIsAskedFirst) {
    const auto sought = second().id();
    const StandInNode first_peer(lacking(MessageSigner(first())));
    const StandInNode second_peer(sending(MessageSigner(second()), key_of(second())));
    Connected connected({session_with(first_peer, first()), session_with(second_peer, second())});
    auto fetch = fetch_from(connected);

    EXPECT_EQ(fetch.fetch(sought), Outcome::Found);
    EXPECT_EQ(first_peer.asked(), 0U);
    ASSERT_EQ(second_peer.asked(), 1U);
    EXPECT_EQ(second_peer.requests().at(0), get_of(sought));
}

TEST_F(FetchTest, EachPeerIsAskedInEachPass) {
    constexpr size_t passes = 4;
    auto settings = quick();
    const StandInNode first_peer(looking(MessageSigner(first()), "0"));
    const StandInNode second_peer(looking(MessageSigner(second()), "0"));
    Connected connected({session_with(first_peer, first()), session_with(second_peer, second())});

    settings.passes = passes;

    auto fetch = fetch_from(connected, settings);

    EXPECT_EQ(fetch.fetch(content_id()), Outcome::NotFound);
    EXPECT_EQ(first_peer.asked(), passes);
    EXPECT_EQ(second_peer.asked(), passes);
}

// A peer that answers 404 is not looking for the content, so only the other,
// which is, may have it by a later pass.
TEST_F(FetchTest, PeerThatAnsweredNotFoundIsNotAskedAgain) {
    const StandInNode first_peer(lacking(MessageSigner(first())));
    const StandInNode second_peer(looking(MessageSigner(second()), "0"));
    Connected connected({session_with(first_peer, first()), session_with(second_peer, second())});
    auto fetch = fetch_from(connected);

    EXPECT_EQ(fetch.fetch(content_id()), Outcome::NotFound);
    EXPECT_EQ(first_peer.asked(), 1U);
    EXPECT_EQ(second_peer.asked(), 3U);
}

// No peer is left to ask again, so the search ends well within the minute a
// pass would wait for one.
TEST_F(FetchTest, SearchDoesNotWaitForPeersThatAnsweredNotFound) {
    auto settings = quick();
    const StandInNode peer(lacking(MessageSigner(first())));
    Connected connected({session_with(peer, first())});

    settings.retry_after_ms = minutes(1);
    settings.failed_search_hold_ms = Fetch::Settings::default_failed_search_hold_ms;

    auto fetch = fetch_from(connected, settings);
    auto searching = async(launch::async, [&fetch] { return fetch.fetch(content_id()); });

    EXPECT_EQ(searching.wait_for(patience), future_status::ready);
    fetch.stop();
    EXPECT_EQ(searching.get(), Outcome::NotFound);
    EXPECT_EQ(peer.asked(), 1U);
}

// The third peer moves the clock on a second as it answers, so a second
// passes in each pass: the second peer, which asked to be left that long, is
// asked in each, and the first, which asked to be left a minute, only once.
TEST_F(FetchTest, PeerIsLeftUntilItsRetryAfterHasPassed) {
    StillClock clock;
    const StandInNode first_peer(looking(MessageSigner(first()), "60"));
    const StandInNode second_peer(looking(MessageSigner(second()), "1"));
    const StandInNode third_peer(looking(MessageSigner(third()), "0"), taking_a_second(clock));
    Connected connected({
        session_with(first_peer, first()),
        session_with(second_peer, second()),
        session_with(third_peer, third()),
    });
    auto fetch = fetch_from(connected, quick(), clock.function());

    EXPECT_EQ(fetch.fetch(content_id()), Outcome::NotFound);
    EXPECT_EQ(first_peer.asked(), 1U);
    EXPECT_EQ(second_peer.asked(), 3U);
    EXPECT_EQ(third_peer.asked(), 3U);
}

// A Retry-After too large to count still holds a peer off, and one that is
// not a number of seconds alone does not.
TEST_F(FetchTest, RetryAfterIsDigitsAloneHoweverMany) {
    const StillClock clock;
    const StandInNode first_peer(looking(MessageSigner(first()), "99999999999999999999999"));
    const StandInNode second_peer(looking(MessageSigner(second()), "60s"));
    Connected connected({session_with(first_peer, first()), session_with(second_peer, second())});
    auto fetch = fetch_from(connected, quick(), clock.function());

    EXPECT_EQ(fetch.fetch(content_id()), Outcome::NotFound);
    EXPECT_EQ(first_peer.asked(), 1U);
    EXPECT_EQ(second_peer.asked(), 3U);
}

// A peer that gave none is no cause for a line.
TEST_F(FetchTest, OnlyARetryAfterThatCannotBeReadIsLogged) {
    const auto is_logged_for = [this](const string& retry_after) {
        const StillClock clock;
        const StandInNode peer(looking(MessageSigner(first()), retry_after));
        Connected connected({session_with(peer, first())});
        auto fetch = fetch_from(connected, quick(), clock.function());

        return is_logged_by([&fetch] { (void)fetch.fetch(content_id()); },
                            "Ignoring the Retry-After from " + first().id().to_string());
    };

    EXPECT_TRUE(is_logged_for("60s"));
    EXPECT_FALSE(is_logged_for("0"));
    EXPECT_FALSE(is_logged_for(""));
}

TEST_F(FetchTest, SearchThatFoundNothingIsHeldOff) {
    StillClock clock;
    const StandInNode peer(lacking(MessageSigner(first())));
    Connected connected({session_with(peer, first())});
    auto fetch = fetch_from(connected, quick(), clock.function());

    EXPECT_EQ(fetch.fetch(content_id()), Outcome::NotFound);
    EXPECT_TRUE(fetch.is_held_off(content_id()));
    EXPECT_EQ(fetch.fetch(content_id()), Outcome::HeldOff);
    EXPECT_EQ(peer.asked(), 1U);

    clock.advance(quick().failed_search_hold_ms);

    EXPECT_FALSE(fetch.is_held_off(content_id()));
    EXPECT_EQ(fetch.fetch(content_id()), Outcome::NotFound);
    EXPECT_EQ(peer.asked(), 2U);
}

// A search that asked no peer set off no search of theirs, which could start
// it again, so another may start at once.
TEST_F(FetchTest, SearchThatAskedNoPeerIsNotHeldOff) {
    Connected connected;
    auto fetch = fetch_from(connected);

    EXPECT_EQ(fetch.fetch(content_id()), Outcome::NotFound);
    EXPECT_FALSE(fetch.is_held_off(content_id()));
}

TEST_F(FetchTest, ContentHeldIsNotAskedFor) {
    const StandInNode peer(sending(MessageSigner(first()), content_text));
    Connected connected({session_with(peer, first())});
    auto fetch = fetch_from(connected);

    store()->put(content_id(), Converter::bytes_of(content_text));

    EXPECT_EQ(fetch.fetch(content_id()), Outcome::Found);
    EXPECT_EQ(peer.asked(), 0U);
}

// The second peer connects as the first answers, and is then asked in the
// same pass.
TEST_F(FetchTest, PeerThatConnectsDuringTheSearchIsAsked) {
    atomic<bool> answered{false};
    const StandInNode first_peer(lacking(MessageSigner(first())), noting(answered));
    const StandInNode second_peer(sending(MessageSigner(second()), content_text));
    const auto first_session = session_with(first_peer, first());
    const auto second_session = session_with(second_peer, second());
    const Fetch::Peers peers = [&] {
        return answered ? vector<Session>{first_session, second_session}
                        : vector<Session>{first_session};
    };
    Fetch fetch(store(), peers, quick());

    EXPECT_EQ(fetch.fetch(content_id()), Outcome::Found);
    EXPECT_EQ(first_peer.asked(), 1U);
    EXPECT_EQ(second_peer.asked(), 1U);
}

// The first peer, whose id the content sought names, is asked first, and its
// unsigned answer ends its session.
TEST_F(FetchTest, PeerThatCannotBeAskedIsPassedOver) {
    const auto sought = first().id();
    const StandInNode first_peer("HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\n\r\n");
    const StandInNode second_peer(sending(MessageSigner(second()), key_of(first())));
    const auto first_session = session_with(first_peer, first());
    Connected connected({first_session, session_with(second_peer, second())});
    auto fetch = fetch_from(connected);

    EXPECT_EQ(fetch.fetch(sought), Outcome::Found);
    EXPECT_EQ(first_peer.asked(), 1U);
    EXPECT_FALSE(first_session->is_open());
    EXPECT_EQ(second_peer.asked(), 1U);
}

// The first peer, whose id the content sought names, is asked first, and
// says nothing until the search has ended.
TEST_F(FetchTest, SilentPeerDoesNotHoldUpTheSearch) {
    const auto sought = first().id();
    promise<void> release;
    const StandInNode silent_peer(lacking(MessageSigner(first())),
                                  waiting_for(release.get_future().share()));
    const StandInNode second_peer(sending(MessageSigner(second()), key_of(first())));
    Connected connected({session_with(silent_peer, first()), session_with(second_peer, second())});
    auto fetch = fetch_from(connected, eager());

    EXPECT_EQ(outcome_of(fetch, sought), Outcome::Found);
    release.set_value();

    EXPECT_EQ(held(sought), key_of(first()));
    EXPECT_EQ(silent_peer.asked(), 1U);
    EXPECT_EQ(second_peer.asked(), 1U);
}

// The first peer takes longer to send its answer than the next peer delay. It
// sends ten times as fast as it must, and no longest wait ends the test, so
// that a machine slow to run this does not fail it.
TEST_F(FetchTest, PeerSendingSteadilyIsWaitedForAlone) {
    constexpr Milliseconds sending_time{2'500};
    constexpr size_t large = 1'000'000;
    auto settings = quick();
    const string content(large, 'x');
    const auto sought = Identifier::of(Converter::bytes_of(content));
    const StandInNode first_peer(sending(MessageSigner(first()), content), nullptr,
                                 steadily_over(sending_time));
    const StandInNode second_peer(sending(MessageSigner(second()), content), nullptr,
                                  steadily_over(sending_time));
    Connected connected({session_with(first_peer, first()), session_with(second_peer, second())});

    settings.longest_wait_ms = minutes(1);

    auto fetch = fetch_from(connected, settings);

    ASSERT_GT(sending_time, settings.next_peer_delay_ms);
    EXPECT_EQ(fetch.fetch(sought), Outcome::Found);
    EXPECT_EQ(first_peer.asked() + second_peer.asked(), 1U);
}

// The first peer, whose id the content sought names, is asked first, and
// drips its answer until the search has ended.
TEST_F(FetchTest, DrippingPeerDoesNotHoldUpTheSearch) {
    const auto sought = first().id();
    promise<void> release;
    const auto dripping = [released = release.get_future().share()](ISocket& connection,
                                                                    const string& answer) {
        trickle(connection, answer, released, 1);
    };
    const StandInNode dripping_peer(sending(MessageSigner(first()), key_of(first())), nullptr,
                                    dripping);
    const StandInNode second_peer(sending(MessageSigner(second()), key_of(first())));
    Connected connected(
        {session_with(dripping_peer, first()), session_with(second_peer, second())});
    auto fetch = fetch_from(connected, eager());

    EXPECT_EQ(outcome_of(fetch, sought), Outcome::Found);
    EXPECT_EQ(second_peer.asked(), 1U);
    release.set_value();
}

// At the speed the first peer asked sends, at most 20 KB/s, the largest object
// would not arrive before its request timed out.
TEST_F(FetchTest, PeerSendingTooSlowlyToFinishDoesNotHoldUpTheSearch) {
    constexpr size_t large = 200'000;
    constexpr size_t slow_piece_bytes = 100;

    expect_found_past_the_first(string(large, 'x'), slow_piece_bytes, eager());
}

TEST_F(FetchTest, PeerSendingFastHoldsUpTheSearchOnlySoLong) {
    constexpr size_t large = 1'000'000;
    constexpr size_t fast_piece_bytes = 1'000;
    constexpr Milliseconds longest_wait{100};
    auto settings = eager();

    settings.longest_wait_ms = longest_wait;
    expect_found_past_the_first(string(large, 'x'), fast_piece_bytes, settings);
}

// Four peers say nothing until the search has ended, whichever are asked first.
TEST_F(FetchTest, SilentPeersDoNotKeepAHealthyOneFromBeingAsked) {
    constexpr size_t silent_count = 4;
    promise<void> release;
    atomic<size_t> asked{0};
    const auto fourth = another("fourth");
    const auto fifth = another("fifth");
    const auto silently =
        trickling_from_the_first(silent_count, asked, release.get_future().share(), 0);
    vector<unique_ptr<StandInNode>> nodes;
    vector<Session> sessions;
    const vector<const NodeIdentity*> peers{
        &first(),
        &second(),
        &third(),
        fourth.get(),
        fifth.get(),
    };

    for (const auto* const peer : peers) {
        nodes.push_back(make_unique<StandInNode>(sending(MessageSigner(*peer), content_text),
                                                 nullptr, silently));
        sessions.push_back(session_with(*nodes.back(), *peer));
    }

    Connected connected(std::move(sessions));
    auto fetch = fetch_from(connected, eager());

    EXPECT_EQ(outcome_of(fetch, content_id()), Outcome::Found);
    EXPECT_EQ(asked, silent_count + 1);
    release.set_value();
}

// The slow peer answers its next request after its late copy, so once that
// answer is here, the copy has come too.
TEST_F(FetchTest, LateCopyIsIgnored) {
    const auto sought = first().id();
    const Channel stored(DataStored::name);
    promise<void> release;
    const StandInNode slow_peer(sending(MessageSigner(first()), key_of(first())),
                                waiting_for(release.get_future().share()));
    const StandInNode second_peer(sending(MessageSigner(second()), key_of(first())));
    const auto slow_session = session_with(slow_peer, first());
    Connected connected({slow_session, session_with(second_peer, second())});
    auto fetch = fetch_from(connected, eager());

    EXPECT_EQ(outcome_of(fetch, sought), Outcome::Found);
    release.set_value();

    EXPECT_TRUE(slow_session->try_ask(DataPath::get(sought)).has_value());
    EXPECT_EQ(stored.size(), 1U);
}

// A search in its last pass has not failed while a peer may yet answer.
TEST_F(FetchTest, SearchEndsOnlyOnceEachPeerHasAnswered) {
    promise<void> release;
    const StandInNode slow_peer(lacking(MessageSigner(first())),
                                waiting_for(release.get_future().share()));
    Connected connected({session_with(slow_peer, first())});
    auto fetch = fetch_from(connected, eager());

    EXPECT_EQ(fetch.fetch(content_id()), Outcome::Waiting);
    EXPECT_FALSE(fetch.is_held_off(content_id()));

    release.set_value();

    EXPECT_EQ(carried_on(fetch, content_id()), Outcome::NotFound);
    EXPECT_TRUE(fetch.is_held_off(content_id()));
    EXPECT_EQ(slow_peer.asked(), 1U);
}

TEST_F(FetchTest, SearchUnderWayIsNotStartedAgain) {
    promise<void> release;
    const StandInNode peer(sending(MessageSigner(first()), content_text),
                           waiting_for(release.get_future().share()));
    Connected connected({session_with(peer, first())});
    auto fetch = fetch_from(connected);
    auto searching = async(launch::async, [&fetch] { return fetch.fetch(content_id()); });

    ASSERT_TRUE(peer.is_asked(1));
    EXPECT_EQ(fetch.fetch(content_id()), Outcome::Searching);

    release.set_value();

    EXPECT_EQ(searching.get(), Outcome::Found);
    EXPECT_EQ(peer.asked(), 1U);
}

// Between its passes a search takes no thread: it is carried on by fetching
// the content again, once the time for its next pass has come.
TEST_F(FetchTest, SearchWaitsForItsNextPassUntilItIsDue) {
    StillClock clock;
    auto settings = patient();
    const StandInNode peer(looking(MessageSigner(first()), "60"));
    Connected connected({session_with(peer, first())});

    settings.passes = 2;

    auto fetch = fetch_from(connected, settings, clock.function());

    EXPECT_EQ(fetch.fetch(content_id()), Outcome::Waiting);

    EXPECT_TRUE(fetch.take_due().empty());
    EXPECT_EQ(fetch.fetch(content_id()), Outcome::Searching);
    EXPECT_EQ(peer.asked(), 1U);

    clock.advance(settings.retry_after_ms);

    EXPECT_EQ(texts_of(fetch.take_due()), vector<string>{content_id().to_string()});
    EXPECT_TRUE(fetch.take_due().empty());
    EXPECT_EQ(fetch.fetch(content_id()), Outcome::NotFound);
    EXPECT_EQ(peer.asked(), settings.passes);
    EXPECT_TRUE(fetch.is_held_off(content_id()));
}

TEST_F(FetchTest, SearchesDueAreGivenSoonestFirst) {
    StillClock clock;
    const auto settings = patient();
    const StandInNode peer(looking(MessageSigner(first()), "60"));
    Connected connected({session_with(peer, first())});
    auto fetch = fetch_from(connected, settings, clock.function());

    EXPECT_EQ(fetch.fetch(second().id()), Outcome::Waiting);
    clock.advance(seconds(1));
    EXPECT_EQ(fetch.fetch(content_id()), Outcome::Waiting);
    clock.advance(settings.retry_after_ms);

    EXPECT_EQ(texts_of(fetch.take_due()),
              (vector<string>{second().id().to_string(), content_id().to_string()}));
}

// Content that came by another way while the search waited ends it.
TEST_F(FetchTest, SearchEndsOnceTheContentIsHeld) {
    StillClock clock;
    const auto settings = patient();
    const StandInNode peer(looking(MessageSigner(first()), "60"));
    Connected connected({session_with(peer, first())});
    auto fetch = fetch_from(connected, settings, clock.function());

    EXPECT_EQ(fetch.fetch(content_id()), Outcome::Waiting);
    store()->put(content_id(), Converter::bytes_of(content_text));
    clock.advance(settings.retry_after_ms);
    EXPECT_EQ(fetch.take_due().size(), 1U);

    EXPECT_EQ(fetch.fetch(content_id()), Outcome::Found);
    EXPECT_EQ(peer.asked(), 1U);
}

TEST_F(FetchTest, StopEndsTheSearches) {
    const StillClock clock;
    const auto settings = patient();
    promise<void> release;
    const StandInNode peer(looking(MessageSigner(first()), "60"),
                           waiting_for(release.get_future().share()));
    Connected connected({session_with(peer, first())});
    auto fetch = fetch_from(connected, settings, clock.function());
    auto searching = async(launch::async, [&fetch] { return fetch.fetch(content_id()); });

    ASSERT_TRUE(peer.is_asked(1));
    fetch.stop();
    release.set_value();

    EXPECT_EQ(searching.get(), Outcome::Stopped);
    EXPECT_FALSE(fetch.is_held_off(content_id()));
    EXPECT_EQ(fetch.fetch(content_id()), Outcome::Stopped);
    EXPECT_EQ(peer.asked(), 1U);
}

TEST_F(FetchTest, SearchesWaitingAreNotDueOnceStopped) {
    StillClock clock;
    const auto settings = patient();
    const StandInNode peer(looking(MessageSigner(first()), "60"));
    Connected connected({session_with(peer, first())});
    auto fetch = fetch_from(connected, settings, clock.function());

    EXPECT_EQ(fetch.fetch(content_id()), Outcome::Waiting);
    fetch.stop();
    clock.advance(settings.retry_after_ms);

    EXPECT_TRUE(fetch.take_due().empty());
    EXPECT_EQ(fetch.fetch(content_id()), Outcome::Stopped);
}

// With 3 passes and a retry after of a minute, a search may last two
// minutes, which the failed search hold must outlast.
TEST_F(FetchTest, SettingsThatCannotBeUsedAreRefused) {
    auto one_pass = quick();
    auto negative_retry_after = quick();
    auto short_hold = quick();
    auto no_hold = quick();
    auto no_delay = quick();
    auto no_wait = quick();
    auto no_speed = quick();

    one_pass.passes = 1;
    negative_retry_after.retry_after_ms = Milliseconds(-1);
    short_hold.retry_after_ms = minutes(1);
    short_hold.failed_search_hold_ms = minutes(2);
    no_hold.failed_search_hold_ms = Milliseconds(0);
    no_delay.next_peer_delay_ms = Milliseconds(0);
    no_wait.longest_wait_ms = Milliseconds(0);
    no_speed.min_bytes_per_second = 0;

    EXPECT_FALSE(refused(quick()));
    EXPECT_TRUE(refused(one_pass));
    EXPECT_TRUE(refused(negative_retry_after));
    EXPECT_TRUE(refused(short_hold));
    EXPECT_TRUE(refused(no_hold));
    EXPECT_TRUE(refused(no_delay));
    EXPECT_TRUE(refused(no_wait));
    EXPECT_TRUE(refused(no_speed));
}

TEST_F(FetchTest, NeedsAStorePeersAndTheTime) {
    Connected connected;

    EXPECT_THROW((void)Fetch(nullptr, connected.peers(), quick()), invalid_argument);
    EXPECT_THROW((void)Fetch(store(), nullptr, quick()), invalid_argument);
    EXPECT_THROW((void)Fetch(store(), connected.peers(), quick(), nullptr),
                 invalid_argument);
}
