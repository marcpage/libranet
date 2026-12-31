#include <gtest/gtest.h>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <exception>
#include <functional>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include "http/Response.hpp"
#include "http/ResponseCode.hpp"
#include "identity/MessageSigner.hpp"
#include "identity/NodeIdentity.hpp"
#include "msg/Channel.hpp"
#include "msg/Message.hpp"
#include "net/Address.hpp"
#include "net/ISocket.hpp"
#include "peer/Fetch.hpp"
#include "peer/PeerConnection.hpp"
#include "peer/PeerSession.hpp"
#include "peer/Seeker.hpp"
#include "peer/tests/Fixtures.hpp"
#include "stats/Recorder.hpp"
#include "storage/DataDir.hpp"
#include "storage/DataNotFound.hpp"
#include "storage/DataStored.hpp"
#include "storage/HashPrefix.hpp"
#include "storage/Identifier.hpp"
#include "storage/tests/Fixtures.hpp"
#include "types/Converter.hpp"

using fixtures::MemorySource;
using fixtures::read_request;
using fixtures::ScratchDirectory;
using fixtures::verifier_of;
using http::Response;
using http::ResponseCode;
using identity::MessageSigner;
using identity::NodeIdentity;
using msg::Channel;
using net::Address;
using net::ISocket;
using peer::Fetch;
using peer::PeerConnection;
using peer::PeerSession;
using peer::Seeker;
using stats::Recorder;
using std::condition_variable;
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
using std::to_string;
using std::unique_lock;
using std::unique_ptr;
using std::vector;
using std::chrono::milliseconds;
using std::chrono::seconds;
using std::chrono::steady_clock;
using std::this_thread::sleep_for;
using storage::DataDir;
using storage::DataNotFound;
using storage::DataStored;
using storage::HashPrefix;
using storage::Identifier;
using testing::Test;
using types::Converter;
using namespace std::chrono_literals;

// The tests only take DataStored, which Fetch posts from another file, so
// nothing here would make its message's virtual to_string(), which next<>()
// casts to.
template class msg::Message<DataStored>;

namespace {

using Outcome = Fetch::Outcome;
using SearchRequested = Recorder::SearchRequested;

// How long to wait, at most, for what is expected, so that a test fails
// rather than waits forever when it does not come; and how long to wait for
// what is not expected.
constexpr auto patience = seconds(10);
constexpr auto quiet = 300ms;

// How often the seeker looks for passes due, and how far apart a search's
// passes are.
constexpr auto check_interval = 5ms;
constexpr auto pass_interval = 20ms;

// The passes a fetch and a search make.
constexpr size_t fetch_passes = 2;
constexpr size_t search_passes = 3;

// How many hex digits a SHA-256 hash has.
constexpr size_t hash_digits = 64;

Identifier identifier_of(char digit) {
    return {"sha256", string(hash_digits, digit)};
}

// Peers that are none, counting how often they are asked for, as a fetch
// asks once a pass and a search once for each time it makes passes. They
// can be held, so that each asking waits until they are let go, as a fetch
// or a search would wait on peers slow to answer.
class CountedPeers {
public:
    [[nodiscard]] std::function<vector<Seeker::Session>()> function() {
        return [this] { return _asked(); };
    }

    void hold() {
        const scoped_lock lock(m_mutex);
        m_held = true;
    }

    void let_go() {
        {
            const scoped_lock lock(m_mutex);
            m_held = false;
        }

        m_changed.notify_all();
    }

    [[nodiscard]] size_t asked() const {
        const scoped_lock lock(m_mutex);
        return m_asked;
    }

    // Whether, within wait, they have been asked for count times in all.
    [[nodiscard]] bool asked_eventually(size_t count,
                                        milliseconds wait = patience) {
        unique_lock lock(m_mutex);
        return m_changed.wait_for(lock, wait, [this, count] { return m_asked >= count; });
    }

    // Whether, within patience, count askings wait at once.
    [[nodiscard]] bool waiting_eventually(size_t count) {
        unique_lock lock(m_mutex);
        return m_changed.wait_for(lock, patience, [this, count] { return m_waiting >= count; });
    }

    [[nodiscard]] size_t waiting() const {
        const scoped_lock lock(m_mutex);
        return m_waiting;
    }

    CountedPeers() = default;
    ~CountedPeers() = default;

    CountedPeers(const CountedPeers&) = delete;
    CountedPeers& operator=(const CountedPeers&) = delete;
    CountedPeers(CountedPeers&&) = delete;
    CountedPeers& operator=(CountedPeers&&) = delete;

private:
    mutable mutex m_mutex;
    condition_variable m_changed;
    size_t m_asked = 0;   // Guarded by m_mutex
    size_t m_waiting = 0; // Guarded by m_mutex
    bool m_held = false;  // Guarded by m_mutex

    // Waits while held, though no longer than patience, so that a test that
    // fails holding them still ends.
    vector<Seeker::Session> _asked() {
        unique_lock lock(m_mutex);

        ++m_asked;
        ++m_waiting;
        m_changed.notify_all();
        (void)m_changed.wait_for(lock, patience, [this] { return !m_held; });
        --m_waiting;
        m_changed.notify_all();
        return {};
    }
};

// A clock that stands still until a test moves it on, so that a search's
// passes come due only when the test says.
class StillClock {
public:
    [[nodiscard]] Seeker::ClockFunction function() {
        return [this] {
            const scoped_lock lock(m_mutex);
            return m_time;
        };
    }

    void move_on(Seeker::Milliseconds interval) {
        const scoped_lock lock(m_mutex);
        m_time += interval;
    }

    StillClock() = default;
    ~StillClock() = default;

    StillClock(const StillClock&) = delete;
    StillClock& operator=(const StillClock&) = delete;
    StillClock(StillClock&&) = delete;
    StillClock& operator=(StillClock&&) = delete;

private:
    mutex m_mutex;
    Seeker::Clock::time_point m_time = Seeker::Clock::now(); // Guarded by m_mutex
};

// Moves clock on, a pass interval at a time, until peers have been asked for
// count times, and says whether they were within patience. A search asks for
// the peers before it makes the passes due, so a move made before then makes
// those passes due again from the time moved to, and the next move is passed
// over. Each making of passes makes at most one of each search, so moving on
// again never makes more than are due.
bool asked_as_clock_moves(StillClock& clock, CountedPeers& peers, size_t count) {
    constexpr auto each_wait = 50ms;
    const auto deadline = steady_clock::now() + patience;

    while (steady_clock::now() < deadline) {
        clock.move_on(pass_interval);

        if (peers.asked_eventually(count, each_wait)) {
            return true;
        }
    }

    return false;
}

// Each test has a fetch, whose peers it counts, and makes a seeker that
// fetches with it, searching peers it counts too.
class SeekerTest : public Test {
protected:
    [[nodiscard]] static Seeker::Settings settings(size_t workers = 2) {
        Seeker::Settings made;

        made.workers = workers;
        made.check_interval_ms = check_interval;
        made.search.passes = search_passes;
        made.search.pass_interval_ms = pass_interval;
        made.search.hold_ms = 1h;
        return made;
    }

    [[nodiscard]] unique_ptr<Seeker> seeker(size_t workers = 2) {
        return make_unique<Seeker>(m_fetch, m_searched.function(), settings(workers));
    }

    // A seeker whose searches keep the time clock gives.
    [[nodiscard]] unique_ptr<Seeker> seeker_by(StillClock& clock) {
        return make_unique<Seeker>(m_fetch, m_searched.function(), settings(),
                                   clock.function());
    }

    [[nodiscard]] CountedPeers& fetched() noexcept {
        return m_fetched;
    }

    [[nodiscard]] CountedPeers& searched() noexcept {
        return m_searched;
    }

    [[nodiscard]] Fetch& fetch() noexcept {
        return m_fetch;
    }

private:
    CountedPeers m_fetched;
    CountedPeers m_searched;
    Fetch m_fetch{make_shared<MemorySource>(), m_fetched.function(),
                  _fetch_settings()};

    [[nodiscard]] static Fetch::Settings _fetch_settings() {
        Fetch::Settings made;

        made.passes = fetch_passes;
        made.retry_after_ms = 0ms;
        made.failed_search_hold_ms = 1h;
        return made;
    }
};

// What the node one hop away holds.
constexpr string_view content_text = "Content one hop away";

// The identifier of the content that is text.
Identifier id_of(string_view text) {
    return Identifier::of(Converter::bytes_of(text));
}

// A node on the loopback address that takes one connection, and answers each
// request on it in turn, until it closes: with content_text when asked for
// it, and otherwise that it is looking, giving no Retry-After.
class NodeOneHopAway {
public:
    // Looks for content_text too the first looking_count times it is asked.
    explicit NodeOneHopAway(MessageSigner signer, size_t looking_count = 0);
    ~NodeOneHopAway();

    [[nodiscard]] Address address() const;

    NodeOneHopAway(const NodeOneHopAway&) = delete;
    NodeOneHopAway& operator=(const NodeOneHopAway&) = delete;
    NodeOneHopAway(NodeOneHopAway&&) = delete;
    NodeOneHopAway& operator=(NodeOneHopAway&&) = delete;

private:
    ISocket::Ptr m_listener;
    MessageSigner m_signer;
    size_t m_looking_count; // Used by m_thread alone
    thread m_thread;

    void _answer_all();
    [[nodiscard]] string _answer_to(const string& request);
};

NodeOneHopAway::NodeOneHopAway(MessageSigner signer, size_t looking_count)
    : m_listener(ISocket::bind(Address("127.0.0.1", 0)))
    , m_signer(std::move(signer))
    , m_looking_count(looking_count) {
    m_listener->listen(1);
    m_thread = thread([this] { _answer_all(); });
}

NodeOneHopAway::~NodeOneHopAway() {
    m_thread.join();
}

Address NodeOneHopAway::address() const {
    return m_listener->local_address();
}

void NodeOneHopAway::_answer_all() {
    try {
        const auto connection = m_listener->accept();

        connection->set_receive_timeout(patience);

        while (const auto request = read_request(*connection)) {
            connection->send_all(_answer_to(*request));
        }
        // The node asking may end the connection while an answer is on its
        // way.
        // NOLINTNEXTLINE(bugprone-empty-catch)
    } catch (const system_error&) {
    } catch (const exception& error) {
        ADD_FAILURE() << "The node failed to answer: " << error.what();
    }
}

string NodeOneHopAway::_answer_to(const string& request) {
    const auto is_for_content = string::npos != request.find(id_of(content_text).to_string());
    Response made;

    if (is_for_content && 0 == m_looking_count) {
        made.set_status_code(ResponseCode::Status::Ok);
        made.set_body(string(content_text));
    } else {
        made.set_status_code(ResponseCode::Status::ServiceUnavailable);
        m_looking_count -= is_for_content ? 1 : 0;
    }

    made.headers().set("Content-Length", to_string(made.body().size()));
    m_signer.sign(made);
    return made.to_string();
}

// Each test has a session with a node one hop away, and a store, which holds
// nothing to start with, that a seeker's fetches keep what they find in.
class SeekerOneHopAwayTest : public SeekerTest {
protected:
    [[nodiscard]] Seeker::Session session_with(const NodeOneHopAway& node) const {
        return make_shared<PeerSession>(
            make_unique<PeerConnection>(node.address(), PeerConnection::Limits{}), m_other.id(),
            MessageSigner(m_this_node), verifier_of(m_keys));
    }

    // A fetch from the peer session is with.
    [[nodiscard]] Fetch fetch_from(const Seeker::Session& session,
                                   const Fetch::Settings& settings = {}) const {
        return {DataDir::create(m_directory.path() / "data"),
                [session] { return vector<Seeker::Session>{session}; }, settings};
    }

    [[nodiscard]] MessageSigner other_signer() const {
        return MessageSigner(m_other);
    }

private:
    ScratchDirectory m_directory;
    shared_ptr<MemorySource> m_keys = make_shared<MemorySource>();
    NodeIdentity m_this_node{m_directory.path() / "this-node.pem", *m_keys};
    NodeIdentity m_other{m_directory.path() / "other.pem", *m_keys};
};

} // namespace

// The searches for what nobody has wait seconds for their next passes, and
// hold up no other fetch meanwhile. A sanitizer slows every request, so there
// the time allowed only tells whether the searches held it up.
TEST_F(SeekerOneHopAwayTest, UnknownContentDoesNotHoldUpOtherFetches) {
    constexpr size_t unknown_count = 100;
#ifdef LIBRANET_SANITIZED
    constexpr auto most_time = patience;
#else
    constexpr auto most_time = 1s;
#endif
    const NodeOneHopAway node(other_signer());
    auto fetch = fetch_from(session_with(node));
    const Seeker made(fetch, searched().function(), settings());
    Channel stored(DataStored::name);

    for (size_t index = 0; index < unknown_count; ++index) {
        Channel::post(DataNotFound::name, DataNotFound{id_of(to_string(index))});
    }

    Channel::post(DataNotFound::name, DataNotFound{id_of(content_text)});

    EXPECT_TRUE(stored.next<DataStored>(most_time));
}

// The node one hop away finds the content by the last pass.
TEST_F(SeekerOneHopAwayTest, AFetchMakesItsNextPassOnceItIsDue) {
    Fetch::Settings quick;
    const NodeOneHopAway node(other_signer(), quick.passes - 1);

    quick.retry_after_ms = pass_interval;

    auto fetch = fetch_from(session_with(node), quick);
    const Seeker made(fetch, searched().function(), settings());
    Channel stored(DataStored::name);

    Channel::post(DataNotFound::name, DataNotFound{id_of(content_text)});

    EXPECT_TRUE(stored.next<DataStored>(patience));
}

TEST_F(SeekerTest, FetchesWhatIsNotFound) {
    const auto made = seeker();

    Channel::post(DataNotFound::name, DataNotFound{identifier_of('a')});

    EXPECT_TRUE(fetched().asked_eventually(fetch_passes)) << fetched().asked();
}

TEST_F(SeekerTest, FetchesNoMoreAtOnceThanItHasWorkers) {
    const auto made = seeker(2);

    fetched().hold();
    Channel::post(DataNotFound::name, DataNotFound{identifier_of('a')});
    Channel::post(DataNotFound::name, DataNotFound{identifier_of('b')});
    Channel::post(DataNotFound::name, DataNotFound{identifier_of('c')});

    ASSERT_TRUE(fetched().waiting_eventually(2)) << fetched().waiting();
    sleep_for(quiet);
    EXPECT_EQ(fetched().waiting(), 2U);

    // Once the two under way end, the third is fetched.
    fetched().let_go();
    EXPECT_TRUE(fetched().asked_eventually(3 * fetch_passes)) << fetched().asked();
}

TEST_F(SeekerTest, ContentWaitingItsTurnIsFetchedOnce) {
    const auto made = seeker(1);

    fetched().hold();
    Channel::post(DataNotFound::name, DataNotFound{identifier_of('a')});
    ASSERT_TRUE(fetched().waiting_eventually(1));
    Channel::post(DataNotFound::name, DataNotFound{identifier_of('b')});
    Channel::post(DataNotFound::name, DataNotFound{identifier_of('b')});
    sleep_for(quiet);
    fetched().let_go();

    ASSERT_TRUE(fetched().asked_eventually(2 * fetch_passes));
    sleep_for(quiet);
    EXPECT_EQ(fetched().asked(), 2 * fetch_passes);
}

// Each pass of a search is made as it comes due, and once the last is made,
// the search ends.
TEST_F(SeekerTest, SearchesThePeersForEachSearchRequested) {
    const auto made = seeker();

    Channel::post(SearchRequested::name, SearchRequested{HashPrefix::parse("ab")});

    ASSERT_TRUE(searched().asked_eventually(search_passes)) << searched().asked();
    sleep_for(quiet);
    EXPECT_EQ(searched().asked(), search_passes);
}

// A search that begins while passes are being made has its first made once
// they are, as they may have passed it over, though no pass has come due
// since. The clock stands still but when the test moves it on, so each
// pass after comes due as the test says, and both searches' passes are made
// together, as they began at one time.
TEST_F(SeekerTest, ASearchRequestedWhilePassesAreMadeIsMadeAfter) {
    StillClock clock;
    const auto made = seeker_by(clock);

    searched().hold();
    Channel::post(SearchRequested::name, SearchRequested{HashPrefix::parse("ab")});
    ASSERT_TRUE(searched().waiting_eventually(1));
    Channel::post(SearchRequested::name, SearchRequested{HashPrefix::parse("cd")});
    sleep_for(quiet);
    EXPECT_EQ(searched().asked(), 1U);
    searched().let_go();

    // The passes due are made once more at once, and then none until the
    // clock moves on.
    ASSERT_TRUE(searched().asked_eventually(2)) << searched().asked();
    sleep_for(quiet);
    EXPECT_EQ(searched().asked(), 2U);

    // Then, as the clock moves on, each pass after the first, until the
    // last: one making of passes for each, as each makes at most one pass of
    // each search.
    ASSERT_TRUE(asked_as_clock_moves(clock, searched(), search_passes + 1)) << searched().asked();

    clock.move_on(pass_interval);
    sleep_for(quiet);
    EXPECT_EQ(searched().asked(), search_passes + 1);
}

// A search the node that asked says may be passed on no more starts none.
TEST_F(SeekerTest, ASearchThatMayBePassedOnNoMoreIsNotMade) {
    const auto made = seeker();

    Channel::post(SearchRequested::name,
                  SearchRequested{HashPrefix::parse("ab"), identifier_of('f'), 0});
    sleep_for(quiet);

    EXPECT_EQ(searched().asked(), 0U);
}

// The fetches under way end as it goes, and none starts after.
TEST_F(SeekerTest, StoppingStopsTheFetches) {
    auto made = seeker();

    made.reset();

    EXPECT_EQ(fetch().fetch(identifier_of('a')), Outcome::Stopped);
    EXPECT_EQ(fetched().asked(), 0U);
}

TEST_F(SeekerTest, RefusesSettingsItCannotUse) {
    auto no_workers = settings();
    auto no_interval = settings();
    auto one_pass = settings();

    no_workers.workers = 0;
    no_interval.check_interval_ms = 0ms;
    one_pass.search.passes = 1;

    EXPECT_THROW(Seeker(fetch(), searched().function(), no_workers), invalid_argument);
    EXPECT_THROW(Seeker(fetch(), searched().function(), no_interval), invalid_argument);
    EXPECT_THROW(Seeker(fetch(), searched().function(), one_pass), invalid_argument);
    EXPECT_THROW(Seeker(fetch(), nullptr, settings()), invalid_argument);
}
