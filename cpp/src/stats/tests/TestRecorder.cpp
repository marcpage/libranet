#include <gtest/gtest.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include <sys/resource.h>

#include "db/Database.hpp"
#include "db/tests/Fixtures.hpp"
#include "eviction/Evictor.hpp"
#include "msg/Channel.hpp"
#include "msg/Message.hpp"
#include "protocol/NodeList.hpp"
#include "protocol/SeekList.hpp"
#include "stats/ContentUses.hpp"
#include "stats/NodeAddresses.hpp"
#include "stats/Recorder.hpp"
#include "stats/tests/Fixtures.hpp"
#include "storage/DataDeleted.hpp"
#include "storage/DataNotFound.hpp"
#include "storage/DataRequested.hpp"
#include "storage/DataShunned.hpp"
#include "storage/DataStored.hpp"
#include "storage/HashPrefix.hpp"
#include "storage/Identifier.hpp"
#include "storage/MemorySource.hpp"

using db::Database;
using db::SqliteError;
using eviction::Evictor;
using fixtures::node;
using fixtures::own_id;
using fixtures::ScratchDirectory;
using fixtures::texts_of;
using msg::Channel;
using protocol::NodeList;
using protocol::SeekList;
using stats::ContentUses;
using stats::NodeAddresses;
using stats::Recorder;
using std::atomic;
using std::back_inserter;
using std::condition_variable;
using std::int64_t;
using std::invalid_argument;
using std::make_shared;
using std::make_unique;
using std::map;
using std::mutex;
using std::nullopt;
using std::optional;
using std::pair;
using std::runtime_error;
using std::scoped_lock;
using std::shared_ptr;
using std::size_t;
using std::sort;
using std::string;
using std::string_view;
using std::to_string;
using std::transform;
using std::unique_lock;
using std::unique_ptr;
using std::vector;
using std::chrono::milliseconds;
using std::chrono::steady_clock;
using std::this_thread::sleep_for;
using storage::DataDeleted;
using storage::DataNotFound;
using storage::DataRequested;
using storage::DataShunned;
using storage::DataStored;
using storage::HashPrefix;
using storage::Identifier;
using storage::MemorySource;
using testing::Test;
using namespace std::chrono_literals;

// The tests only take the lists the recorder posts, from another file, so
// nothing here would make their messages' virtual to_string(), which
// next<>() casts to.
template class msg::Message<Recorder::NodesUpdated>;
template class msg::Message<Recorder::CandidatesUpdated>;
template class msg::Message<Recorder::SeekUpdated>;
template class msg::Message<Evictor::Candidates>;

namespace {

using Candidate = NodeAddresses::Candidate;
using CandidatesRequested = Evictor::CandidatesRequested;
using CandidatesUpdated = Recorder::CandidatesUpdated;
using Clock = Recorder::Clock;
using ConnectionFailed = Recorder::ConnectionFailed;
using ConnectionOpened = Recorder::ConnectionOpened;
using NodesReceived = Recorder::NodesReceived;
using NodesUpdated = Recorder::NodesUpdated;
using SearchRequested = Recorder::SearchRequested;
using SeekUpdated = Recorder::SeekUpdated;
using Settings = Recorder::Settings;
using Source = NodeAddresses::Source;
using Texts = vector<string>;
// An entry of a node list, as endpoint and node id.
using Named = pair<string, string>;
// A candidate, as node id and endpoints.
using Dialable = pair<string, vector<string>>;

// How long a test waits for a list to be posted. A wait ends as soon as one
// is, so only a failing test waits this long; it is generous because a
// sanitizer build, sharing a slow machine with other tests, can take far
// longer than a test run alone.
constexpr auto post_timeout = 5s;

// How long a test watches for a list that should not be posted: many
// derive intervals.
constexpr auto quiet_time = 50ms;

// Short, so that the tests see many derivations.
constexpr auto derive_interval = 2ms;

// How long the tests seek each entry for.
constexpr auto seek_entry_ttl = 10s;

// How many bytes the content the tests store takes, and as much as content
// may take (HighLevelDesign §4.3).
constexpr size_t stored_size = 5;
constexpr size_t largest_size = 1'048'576;

// When the tests' clock starts, in whole seconds, as the table keeps times
// to the millisecond. With every time the same, the lists are in the order
// of their endpoints and node ids.
constexpr auto start = Clock::time_point(1'700'000'000s);

// Endpoints, at addresses set aside for documentation (RFC 5737).
constexpr string_view first = "http://203.0.113.1:4300";
constexpr string_view second = "http://203.0.113.2:4300";
constexpr string_view third = "http://203.0.113.3:4300";
constexpr string_view own_endpoint = "http://198.51.100.7:4300";

// The content whose hash is digit, over and over.
Identifier content(char digit) {
    return node(digit);
}

// The settings the tests derive with, and limits.
Settings test_settings(NodeAddresses::Limits limits = {}) {
    return {derive_interval, limits, seek_entry_ttl};
}

// A list naming each node of digits at the endpoint beside it.
NodeList list_of(const vector<pair<string_view, char>>& entries) {
    NodeList list;

    for (const auto& [endpoint, digit] : entries) {
        list.add(string(endpoint), node(digit));
    }

    return list;
}

// The entry naming the node of digit at endpoint.
Named named(string_view endpoint, char digit) {
    return {string(endpoint), node(digit).to_string()};
}

// The candidate dialing the node of digit at endpoints.
Dialable dialable(char digit, const vector<string>& endpoints) {
    return {node(digit).to_string(), endpoints};
}

// The endpoint and node id of each entry of list, in order.
vector<Named> entries_of(const NodeList& list) {
    vector<Named> entries;

    transform(list.entries().begin(), list.entries().end(), back_inserter(entries),
              [](const NodeList::Entry& entry) {
        return Named(entry.endpoint, entry.node_id.to_string());
    });
    return entries;
}

// The node id and endpoints of each of candidates, in order.
vector<Dialable> dialable_of(const vector<Candidate>& candidates) {
    vector<Dialable> found;

    transform(candidates.begin(), candidates.end(), back_inserter(found),
              [](const Candidate& candidate) {
        return Dialable(candidate.node_id.to_string(), candidate.endpoints);
    });
    return found;
}

// Whether a Recorder refuses own_endpoints or settings as invalid.
bool refused(const ScratchDirectory& directory, const vector<string>& own_endpoints,
             Settings settings) {
    try {
        (void)Recorder(make_shared<MemorySource>(), directory.database(), own_id(), own_endpoints,
                       settings);
    } catch (const invalid_argument&) {
        return true;
    }

    return false;
}

// Keeps the process from writing to a file, as a full disk does, until it
// goes.
class NoWrites {
public:
    NoWrites() {
        if (0 != ::getrlimit(RLIMIT_FSIZE, &m_before)) {
            throw runtime_error("Could not read the limit on the size of files");
        }

        auto none = m_before;

        none.rlim_cur = 0;

        if (0 != ::setrlimit(RLIMIT_FSIZE, &none)) {
            throw runtime_error("Could not lower the limit on the size of files");
        }
    }

    ~NoWrites() {
        (void)::setrlimit(RLIMIT_FSIZE, &m_before);
        (void)std::signal(SIGXFSZ, m_handler);
    }

    NoWrites(const NoWrites&) = delete;
    NoWrites& operator=(const NoWrites&) = delete;
    NoWrites(NoWrites&&) = delete;
    NoWrites& operator=(NoWrites&&) = delete;

private:
    using Handler = void (*)(int);

    // Ignored first, as a write over the limit otherwise ends the process.
    Handler m_handler = std::signal(SIGXFSZ, SIG_IGN);
    rlimit m_before{};
};

// A store that a test adds to while the recorder runs, and that counts the
// times it is compared with the records.
class CountingSource : public MemorySource {
public:
    void put(const Identifier& identifier, const Data& body) const override;
    [[nodiscard]] vector<Held> held() const override;

    [[nodiscard]] size_t comparisons() const;
    // Whether it has been compared count times, waiting until it has.
    [[nodiscard]] bool compared(size_t count) const;

private:
    mutable mutex m_mutex;
    mutable condition_variable m_compared;
    mutable size_t m_comparisons = 0; // Guarded by m_mutex
};

void CountingSource::put(const Identifier& identifier, const Data& body) const {
    const scoped_lock lock(m_mutex);

    MemorySource::put(identifier, body);
}

vector<MemorySource::Held> CountingSource::held() const {
    const scoped_lock lock(m_mutex);

    ++m_comparisons;
    m_compared.notify_all();
    return MemorySource::held();
}

size_t CountingSource::comparisons() const {
    const scoped_lock lock(m_mutex);

    return m_comparisons;
}

bool CountingSource::compared(size_t count) const {
    unique_lock lock(m_mutex);

    return m_compared.wait_for(lock, post_timeout, [this, count] {
        return m_comparisons >= count;
    });
}

// A recorder on a database of the test's own, with a clock that stands
// still until a test moves it on, and channels that take the lists it
// posts, made before it so that they take the first.
class RecorderTest : public Test {
protected:
    // Starts the recorder, again if it was running, with settings.
    void start_recording(Settings new_settings = test_settings());
    // Stops the recorder, which closes the database.
    void stop_recording() noexcept;
    // Has the store hold size bytes as the content of digit, with nothing
    // posted.
    void hold(char digit, size_t size) const;
    // Moves the clock on, which the recorder's thread reads.
    void advance(milliseconds duration) noexcept;

    // The next node list, candidates, or seek list posted. Throws
    // std::runtime_error if none is posted in time.
    [[nodiscard]] NodesUpdated next_nodes();
    [[nodiscard]] CandidatesUpdated next_candidates();
    [[nodiscard]] SeekUpdated next_seek();
    // Whether no list is posted for a while.
    [[nodiscard]] bool quiet();
    // The identifier and size of each object the recorder answers request
    // with, in order. Throws std::runtime_error if it does not answer in
    // time.
    [[nodiscard]] Texts answer_to(CandidatesRequested request);
    // The addresses of the node of digit, read from the database once the
    // recorder has stopped.
    [[nodiscard]] vector<NodeAddresses::Address> addresses_of(char digit) const;
    // What the database says of the content of digit.
    [[nodiscard]] optional<ContentUses::Uses> uses_of(char digit) const;
    // Whether the database comes to say that the content of digit is held.
    [[nodiscard]] bool committed(char digit) const;
    // Whether the database comes to say that the content of digit is shunned.
    [[nodiscard]] bool shunning_committed(char digit) const;
    // The content a recorder made next would find shunned, in order.
    [[nodiscard]] Texts shunned() const;
    [[nodiscard]] const CountingSource& store() const noexcept;

private:
    // Whether the database comes to say of the content of digit what is_so
    // looks for.
    [[nodiscard]] bool _eventually(char digit, bool (*is_so)(const ContentUses::Uses&)) const;

    ScratchDirectory m_directory;
    shared_ptr<CountingSource> m_store = make_shared<CountingSource>();
    Channel m_nodes{NodesUpdated::name};
    Channel m_candidates{CandidatesUpdated::name};
    Channel m_seek{SeekUpdated::name};
    Channel m_answers{Evictor::Candidates::name};
    // How far the clock has moved on from start.
    atomic<int64_t> m_elapsed_milliseconds{0};
    unique_ptr<Recorder> m_recorder;
};

void RecorderTest::start_recording(Settings new_settings) {
    stop_recording();
    m_recorder = make_unique<Recorder>(
        m_store, m_directory.database(), own_id(), vector<string>{string(own_endpoint)},
        new_settings, [this] { return start + milliseconds(m_elapsed_milliseconds); });
}

void RecorderTest::stop_recording() noexcept {
    m_recorder.reset();
}

void RecorderTest::hold(char digit, size_t size) const {
    m_store->put(content(digit), MemorySource::Data(size));
}

void RecorderTest::advance(milliseconds duration) noexcept {
    m_elapsed_milliseconds += duration.count();
}

NodesUpdated RecorderTest::next_nodes() {
    auto posted = m_nodes.next<NodesUpdated>(post_timeout);

    if (!posted) {
        throw runtime_error("No node list was posted");
    }

    return std::move(*posted);
}

CandidatesUpdated RecorderTest::next_candidates() {
    auto posted = m_candidates.next<CandidatesUpdated>(post_timeout);

    if (!posted) {
        throw runtime_error("No candidates were posted");
    }

    return std::move(*posted);
}

SeekUpdated RecorderTest::next_seek() {
    auto posted = m_seek.next<SeekUpdated>(post_timeout);

    if (!posted) {
        throw runtime_error("No seek list was posted");
    }

    return std::move(*posted);
}

bool RecorderTest::quiet() {
    const auto nodes = m_nodes.next<NodesUpdated>(quiet_time);
    const auto candidates = m_candidates.next<CandidatesUpdated>(quiet_time);
    const auto seek = m_seek.next<SeekUpdated>(quiet_time);

    return !nodes && !candidates && !seek;
}

Texts RecorderTest::answer_to(CandidatesRequested request) {
    Channel::post(CandidatesRequested::name, std::move(request));

    const auto answer = m_answers.next<Evictor::Candidates>(post_timeout);
    Texts objects;

    if (!answer) {
        throw runtime_error("No candidates were listed");
    }

    transform(answer->objects.begin(), answer->objects.end(), back_inserter(objects),
              [](const Evictor::Held& object) {
        return object.identifier.to_string() + " " + to_string(object.size);
    });
    return objects;
}

vector<NodeAddresses::Address> RecorderTest::addresses_of(char digit) const {
    Database database(m_directory.database(), NodeAddresses::schema);
    const NodeAddresses addresses(database, NodeAddresses::Limits());

    return addresses.addresses(node(digit));
}

optional<ContentUses::Uses> RecorderTest::uses_of(char digit) const {
    Database database(m_directory.database(), ContentUses::schema);
    const ContentUses content_uses(database);

    return content_uses.uses(node(digit));
}

bool RecorderTest::committed(char digit) const {
    return _eventually(digit, [](const ContentUses::Uses& uses) { return uses.size.has_value(); });
}

bool RecorderTest::shunning_committed(char digit) const {
    return _eventually(digit,
                       [](const ContentUses::Uses& uses) { return uses.shunned_at.has_value(); });
}

Texts RecorderTest::shunned() const {
    auto texts = texts_of(Recorder::shunned_in(m_directory.database()));

    sort(texts.begin(), texts.end());
    return texts;
}

bool RecorderTest::_eventually(char digit, bool (*is_so)(const ContentUses::Uses&)) const {
    const auto deadline = steady_clock::now() + post_timeout;

    while (!is_so(uses_of(digit).value_or(ContentUses::Uses()))) {
        if (steady_clock::now() > deadline) {
            return false;
        }

        sleep_for(derive_interval);
    }

    return true;
}

const CountingSource& RecorderTest::store() const noexcept {
    return *m_store;
}

// The recorder, once it has posted the lists it starts with.
class StartedRecorderTest : public RecorderTest {
protected:
    StartedRecorderTest();
};

StartedRecorderTest::StartedRecorderTest() {
    start_recording();
    (void)next_nodes();
    (void)next_candidates();
    (void)next_seek();
}

// The identifier and size of the content of digit, as a list of what to
// let go of names it.
string listed(char digit, size_t size) {
    return content(digit).to_string() + " " + to_string(size);
}

// Has the recorder hold, all stored now: b and c, small and never asked
// for, alike but for their hashes; d, as large as content may be; e, small
// and asked for twice; f, deleted since; and this node's own key. None of
// their hashes shares a leading bit with this node's id, so how far each
// is plays no part, and none has gone unused for any time, so neither does
// that.
void store_to_rank() {
    Channel::post(DataStored::name, DataStored{content('c'), nullopt, stored_size});
    Channel::post(DataStored::name, DataStored{content('b'), nullopt, stored_size});
    Channel::post(DataStored::name, DataStored{content('d'), nullopt, largest_size});
    Channel::post(DataStored::name, DataStored{content('e'), nullopt, stored_size});
    Channel::post(DataRequested::name, DataRequested{content('e')});
    Channel::post(DataRequested::name, DataRequested{content('e')});
    Channel::post(DataStored::name, DataStored{content('f'), nullopt, stored_size});
    Channel::post(DataDeleted::name, DataDeleted{content('f'), stored_size});
    Channel::post(DataStored::name, DataStored{own_id(), nullopt, stored_size});
}

} // namespace

TEST_F(RecorderTest, PostsTheListsAsItStarts) {
    start_recording();

    const auto nodes = next_nodes();
    const auto candidates = next_candidates();
    const auto seek = next_seek();

    EXPECT_EQ(entries_of(nodes.nodes), vector<Named>{named(own_endpoint, '0')});
    EXPECT_TRUE(nodes.added.entries().empty());
    EXPECT_TRUE(candidates.candidates.empty());
    EXPECT_TRUE(seek.seek_list.data().empty());
    EXPECT_TRUE(seek.seek_list.search().empty());
}

TEST_F(StartedRecorderTest, ListsThatHaveNotChangedAreNotPostedAgain) {
    EXPECT_TRUE(quiet());
}

TEST_F(StartedRecorderTest, TheAddressesAListNamesAreCandidates) {
    Channel::post(NodesReceived::name, NodesReceived{list_of({{second, 'b'}, {first, 'a'}}), {}});

    const auto candidates = next_candidates();

    EXPECT_EQ(dialable_of(candidates.candidates),
              (vector<Dialable>{dialable('a', {string(first)}),
                                dialable('b', {string(second)})}));
}

TEST_F(StartedRecorderTest, EachAddressIsKeptAsItWasLearnedNotYetTried) {
    const map<string, Source> sources{{string(first), Source::Advertised}};

    Channel::post(NodesReceived::name,
                  NodesReceived{list_of({{first, 'a'}, {second, 'a'}}), sources});
    (void)next_candidates();
    stop_recording();

    const auto addresses = addresses_of('a');

    ASSERT_EQ(addresses.size(), 2U);
    EXPECT_EQ(addresses.at(0).endpoint, first);
    EXPECT_EQ(addresses.at(0).source, Source::Advertised);
    EXPECT_EQ(addresses.at(0).attempts, 0);
    EXPECT_EQ(addresses.at(1).endpoint, second);
    EXPECT_EQ(addresses.at(1).source, Source::Relayed);
    EXPECT_EQ(addresses.at(1).attempts, 0);
}

TEST_F(StartedRecorderTest, TheAddressesAreRememberedAfterARestart) {
    Channel::post(NodesReceived::name, NodesReceived{list_of({{first, 'a'}}), {}});
    (void)next_candidates();
    start_recording();
    (void)next_nodes();

    const auto candidates = next_candidates();

    EXPECT_EQ(dialable_of(candidates.candidates),
              vector<Dialable>{dialable('a', {string(first)})});
}

TEST_F(StartedRecorderTest, ANodeReachedIsNamedInTheNodeListAndAsNew) {
    Channel::post(ConnectionOpened::name, ConnectionOpened{node('a'), string(first)});

    const auto nodes = next_nodes();

    EXPECT_EQ(entries_of(nodes.nodes),
              (vector<Named>{named(own_endpoint, '0'), named(first, 'a')}));
    EXPECT_EQ(entries_of(nodes.added), vector<Named>{named(first, 'a')});
}

TEST_F(StartedRecorderTest, OnlyWhatTheListBeforeDidNotNameIsNew) {
    Channel::post(ConnectionOpened::name, ConnectionOpened{node('a'), string(first)});
    (void)next_nodes();
    Channel::post(ConnectionOpened::name, ConnectionOpened{node('b'), string(second)});

    const auto nodes = next_nodes();

    EXPECT_EQ(entries_of(nodes.nodes), (vector<Named>{named(own_endpoint, '0'),
                                                      named(first, 'a'), named(second, 'b')}));
    EXPECT_EQ(entries_of(nodes.added), vector<Named>{named(second, 'b')});
}

TEST_F(StartedRecorderTest, ANodeThatFailedSinceItWasReachedIsLeftOutOfTheNodeList) {
    Channel::post(ConnectionOpened::name, ConnectionOpened{node('a'), string(first)});
    (void)next_nodes();
    Channel::post(ConnectionFailed::name, ConnectionFailed{node('a'), string(first)});

    const auto nodes = next_nodes();

    EXPECT_EQ(entries_of(nodes.nodes), vector<Named>{named(own_endpoint, '0')});
    EXPECT_TRUE(nodes.added.entries().empty());
}

TEST_F(RecorderTest, AnAddressThatFailedTooOftenIsNoLongerACandidate) {
    start_recording(test_settings({1, 1}));
    (void)next_nodes();
    (void)next_candidates();
    (void)next_seek();
    Channel::post(NodesReceived::name, NodesReceived{list_of({{first, 'a'}}), {}});
    (void)next_candidates();
    Channel::post(ConnectionFailed::name, ConnectionFailed{node('a'), string(first)});

    const auto candidates = next_candidates();

    EXPECT_TRUE(candidates.candidates.empty());
    stop_recording();
    EXPECT_TRUE(addresses_of('a').empty());
}

// The recorder takes events in the order they are posted, so once a node
// list naming a node reached after them is posted, the content events
// before it are recorded.
TEST_F(StartedRecorderTest, HowContentIsUsedIsRecorded) {
    constexpr size_t size = 5;

    Channel::post(DataStored::name, DataStored{node('c'), node('a'), size});
    Channel::post(DataRequested::name, DataRequested{node('c')});
    Channel::post(DataRequested::name, DataRequested{node('c')});
    Channel::post(DataRequested::name, DataRequested{node('d')});
    Channel::post(ConnectionOpened::name, ConnectionOpened{node('a'), string(first)});
    (void)next_nodes();
    stop_recording();

    const auto stored = uses_of('c').value_or(ContentUses::Uses());
    const auto missing = uses_of('d').value_or(ContentUses::Uses());

    EXPECT_EQ(stored.size, size);
    EXPECT_EQ(stored.last_stored, start);
    EXPECT_EQ(stored.last_requested, start);
    EXPECT_EQ(stored.requests, 2);
    EXPECT_FALSE(missing.size.has_value());
    EXPECT_EQ(missing.last_requested, start);
    EXPECT_EQ(missing.requests, 1);
    EXPECT_FALSE(uses_of('e').has_value());
}

TEST_F(StartedRecorderTest, ContentDeletedIsRecorded) {
    Channel::post(DataStored::name, DataStored{content('c'), nullopt, stored_size});
    Channel::post(DataDeleted::name, DataDeleted{content('c'), stored_size});
    Channel::post(ConnectionOpened::name, ConnectionOpened{node('a'), string(first)});
    (void)next_nodes();
    stop_recording();

    const auto deleted = uses_of('c').value_or(ContentUses::Uses());

    EXPECT_FALSE(deleted.size.has_value());
    EXPECT_EQ(deleted.last_stored, start);
}

TEST_F(StartedRecorderTest, WhatItRecordedIsKeptBeforeItDerivesTheLists) {
    Channel::post(DataRequested::name, DataRequested{content('c')});
    Channel::post(ConnectionOpened::name, ConnectionOpened{node('a'), string(first)});
    (void)next_nodes();

    EXPECT_TRUE(uses_of('c').has_value());
}

// Each event kept on its own would write to the disk for each GET and
// search.
TEST_F(RecorderTest, WhatItRecordsBetweenDerivationsIsKeptTogether) {
    auto settings = test_settings();

    settings.derive_interval_ms = 1h;
    start_recording(settings);
    (void)next_seek();
    Channel::post(DataStored::name, DataStored{content('c'), nullopt, stored_size});

    // The recorder reads what it has not yet kept.
    EXPECT_EQ(answer_to({1, {}}), Texts{listed('c', stored_size)});
    EXPECT_FALSE(uses_of('c').has_value());

    stop_recording();

    EXPECT_TRUE(uses_of('c').has_value());
}

// Small content never asked for scores highest, then content of 1 MiB,
// whose size counts for a tenth, then content asked for most, which counts
// for a hundredth (eviction::Scorer).
TEST_F(StartedRecorderTest, WhatIsHeldIsListedInTheOrderToLetItGo) {
    store_to_rank();

    EXPECT_EQ(answer_to({largest_size * 2, {}}),
              (Texts{listed('b', stored_size), listed('c', stored_size),
                     listed('d', largest_size), listed('e', stored_size)}));
}

TEST_F(StartedRecorderTest, OnlyAsMuchIsListedAsFreesTheBytesAskedFor) {
    store_to_rank();

    EXPECT_EQ(answer_to({stored_size + 1, {}}),
              (Texts{listed('b', stored_size), listed('c', stored_size)}));
    EXPECT_EQ(answer_to({1, {content('b'), content('c')}}), Texts{listed('d', largest_size)});
    EXPECT_TRUE(answer_to({1, {content('b'), content('c'), content('d'), content('e')}}).empty());
}

TEST_F(RecorderTest, NoMoreAreListedThanMayBe) {
    auto settings = test_settings();

    settings.max_candidates = 2;
    start_recording(settings);
    store_to_rank();

    EXPECT_EQ(answer_to({largest_size * 2, {}}),
              (Texts{listed('b', stored_size), listed('c', stored_size)}));
}

// With being asked for counting for nothing, only size sets them apart.
TEST_F(RecorderTest, WhatIsHeldIsWeighedByTheFloorsItIsGiven) {
    auto settings = test_settings();

    settings.eviction_floors.factor = 1.0;
    start_recording(settings);
    store_to_rank();

    EXPECT_EQ(answer_to({largest_size * 2, {}}),
              (Texts{listed('b', stored_size), listed('c', stored_size),
                     listed('e', stored_size), listed('d', largest_size)}));
}

TEST_F(RecorderTest, WhatTheStoreHoldsUnrecordedIsListedOnceItStarts) {
    hold('b', stored_size);
    start_recording();

    EXPECT_EQ(answer_to({largest_size, {}}), Texts{listed('b', stored_size)});
}

TEST_F(StartedRecorderTest, WhatTheStoreNoLongerHoldsIsNotListedAfterARestart) {
    Channel::post(DataStored::name, DataStored{content('b'), nullopt, stored_size});
    ASSERT_EQ(answer_to({largest_size, {}}), Texts{listed('b', stored_size)});
    start_recording();

    EXPECT_TRUE(answer_to({largest_size, {}}).empty());
}

TEST_F(StartedRecorderTest, WhatTheStoreHoldsInAnotherSizeTakesThatSizeAfterARestart) {
    Channel::post(DataStored::name, DataStored{content('b'), nullopt, stored_size});
    ASSERT_EQ(answer_to({largest_size, {}}), Texts{listed('b', stored_size)});
    stop_recording();
    hold('b', stored_size + 1);
    start_recording();

    EXPECT_EQ(answer_to({largest_size, {}}), Texts{listed('b', stored_size + 1)});
}

TEST_F(StartedRecorderTest, WhatIsRecordedAsTheStoreHoldsItIsKeptAfterARestart) {
    Channel::post(DataStored::name, DataStored{content('b'), nullopt, stored_size});
    Channel::post(DataRequested::name, DataRequested{content('b')});
    ASSERT_EQ(answer_to({largest_size, {}}), Texts{listed('b', stored_size)});
    stop_recording();
    hold('b', stored_size);
    advance(1s);
    start_recording();
    ASSERT_EQ(answer_to({largest_size, {}}), Texts{listed('b', stored_size)});
    stop_recording();

    const auto uses = uses_of('b').value_or(ContentUses::Uses());

    EXPECT_EQ(uses.last_stored, start);
    EXPECT_EQ(uses.requests, 1);
}

TEST_F(StartedRecorderTest, WhatACommitThatFailsLosesIsRecordedWithoutARestart) {
    ASSERT_TRUE(store().compared(1));

    {
        const NoWrites full_disk;

        hold('b', stored_size);
        Channel::post(DataStored::name, DataStored{content('b'), nullopt, stored_size});
        EXPECT_TRUE(store().compared(2));
    }

    EXPECT_TRUE(committed('b'));
}

TEST_F(StartedRecorderTest, TheStoreIsComparedUntilWhatThatRecordsIsCommitted) {
    ASSERT_TRUE(store().compared(1));

    {
        const NoWrites full_disk;

        hold('b', stored_size);
        Channel::post(DataStored::name, DataStored{content('b'), nullopt, stored_size});
        // The second records b again, and the third follows its failed commit.
        EXPECT_TRUE(store().compared(3));
    }

    ASSERT_TRUE(committed('b'));

    const auto comparisons = store().comparisons();

    sleep_for(quiet_time);

    EXPECT_EQ(store().comparisons(), comparisons);
}

TEST_F(StartedRecorderTest, TheStoreIsComparedOnlyOnceWhileCommitsSucceed) {
    ASSERT_TRUE(store().compared(1));
    Channel::post(DataStored::name, DataStored{content('b'), nullopt, stored_size});
    ASSERT_TRUE(committed('b'));
    sleep_for(quiet_time);

    EXPECT_EQ(store().comparisons(), 1U);
}

TEST_F(StartedRecorderTest, KeepsRecordingAfterAnEventItCannotRecord) {
    Channel::post(ConnectionOpened::name, ConnectionOpened{node('a'), "not an endpoint"});
    Channel::post(ConnectionOpened::name, ConnectionOpened{node('b'), string(third)});

    const auto nodes = next_nodes();

    EXPECT_EQ(entries_of(nodes.added), vector<Named>{named(third, 'b')});
}

TEST_F(StartedRecorderTest, AnEventOfAnotherKindUnderItsNamesIsLetGo) {
    Channel::post(NodesReceived::name, string("not a node list"));
    Channel::post(ConnectionOpened::name, ConnectionOpened{node('a'), string(first)});

    const auto nodes = next_nodes();

    EXPECT_EQ(entries_of(nodes.added), vector<Named>{named(first, 'a')});
}

TEST_F(StartedRecorderTest, ContentNotFoundIsSoughtAtOnce) {
    Channel::post(DataNotFound::name, DataNotFound{content('a')});

    const auto seek = next_seek();

    EXPECT_EQ(texts_of(seek.seek_list.data()), Texts{content('a').to_string()});
    EXPECT_TRUE(seek.seek_list.search().empty());
}

TEST_F(StartedRecorderTest, ASearchIsSoughtAtOnce) {
    Channel::post(SearchRequested::name, SearchRequested{HashPrefix::parse("0123")});

    const auto seek = next_seek();

    EXPECT_TRUE(seek.seek_list.data().empty());
    EXPECT_EQ(texts_of(seek.seek_list.search()), Texts{"0123"});
}

TEST_F(StartedRecorderTest, WhatIsSoughtAgainIsNotPostedAgain) {
    Channel::post(DataNotFound::name, DataNotFound{content('a')});
    (void)next_seek();
    Channel::post(DataNotFound::name, DataNotFound{content('a')});

    EXPECT_TRUE(quiet());
}

TEST_F(StartedRecorderTest, ASearchSoughtAgainIsNotPostedAgain) {
    Channel::post(SearchRequested::name, SearchRequested{HashPrefix::parse("0123")});
    (void)next_seek();
    Channel::post(SearchRequested::name, SearchRequested{HashPrefix::parse("0123")});

    EXPECT_TRUE(quiet());
}

TEST_F(StartedRecorderTest, ContentStoredIsNoLongerSought) {
    Channel::post(DataNotFound::name, DataNotFound{content('a')});
    Channel::post(DataNotFound::name, DataNotFound{content('b')});
    (void)next_seek();
    (void)next_seek();
    Channel::post(DataStored::name, DataStored{content('a'), node('c'), stored_size});

    const auto seek = next_seek();

    EXPECT_EQ(texts_of(seek.seek_list.data()), Texts{content('b').to_string()});
}

TEST_F(StartedRecorderTest, ContentStoredThatWasNotSoughtChangesNothing) {
    Channel::post(DataStored::name, DataStored{content('a'), nullopt, stored_size});

    EXPECT_TRUE(quiet());
}

TEST_F(StartedRecorderTest, AnEntryIsNoLongerSoughtOnceItsTtlHasPassed) {
    Channel::post(DataNotFound::name, DataNotFound{content('a')});
    Channel::post(SearchRequested::name, SearchRequested{HashPrefix::parse("0123")});
    (void)next_seek();
    (void)next_seek();
    advance(seek_entry_ttl);

    const auto seek = next_seek();

    EXPECT_TRUE(seek.seek_list.data().empty());
    EXPECT_TRUE(seek.seek_list.search().empty());
}

TEST_F(StartedRecorderTest, WhatIsSoughtIsRememberedAfterARestart) {
    Channel::post(DataNotFound::name, DataNotFound{content('a')});
    (void)next_seek();
    start_recording();

    const auto seek = next_seek();

    EXPECT_EQ(texts_of(seek.seek_list.data()), Texts{content('a').to_string()});
}

// A crash does not undo it, though what is recorded with it may wait.
TEST_F(RecorderTest, AShunningIsCommittedAtOnce) {
    auto settings = test_settings();

    settings.derive_interval_ms = 1h;
    start_recording(settings);
    (void)next_seek();
    Channel::post(DataShunned::name, DataShunned{content('a')});
    // Answered once the shunning before it is recorded.
    (void)answer_to({1, {}});

    EXPECT_EQ(uses_of('a').value_or(ContentUses::Uses()).shunned_at, start);
}

TEST_F(StartedRecorderTest, AShunningThatCannotBeCommittedIsTriedAgain) {
    ASSERT_TRUE(store().compared(1));

    {
        const NoWrites full_disk;

        Channel::post(DataShunned::name, DataShunned{content('a')});
        EXPECT_TRUE(store().compared(2));
    }

    EXPECT_TRUE(shunning_committed('a'));
}

TEST_F(StartedRecorderTest, ContentShunnedIsNoLongerSought) {
    Channel::post(DataNotFound::name, DataNotFound{content('a')});
    Channel::post(DataNotFound::name, DataNotFound{content('b')});
    (void)next_seek();
    (void)next_seek();
    Channel::post(DataShunned::name, DataShunned{content('a')});

    const auto seek = next_seek();

    EXPECT_EQ(texts_of(seek.seek_list.data()), Texts{content('b').to_string()});
}

TEST_F(StartedRecorderTest, ShunnedContentAskedForIsNotSought) {
    Channel::post(DataShunned::name, DataShunned{content('a')});
    Channel::post(DataNotFound::name, DataNotFound{content('a')});
    Channel::post(DataNotFound::name, DataNotFound{content('b')});

    const auto seek = next_seek();

    EXPECT_EQ(texts_of(seek.seek_list.data()), Texts{content('b').to_string()});
}

TEST_F(StartedRecorderTest, WhatIsShunnedIsReadOnceItHasStopped) {
    Channel::post(DataShunned::name, DataShunned{content('b')});
    Channel::post(DataShunned::name, DataShunned{content('a')});
    Channel::post(DataStored::name, DataStored{content('c'), nullopt, stored_size});
    (void)answer_to({1, {}});
    stop_recording();

    EXPECT_EQ(shunned(), (Texts{content('a').to_string(), content('b').to_string()}));
}

TEST_F(RecorderTest, NothingIsShunnedInANewDatabase) {
    EXPECT_TRUE(shunned().empty());
}

TEST(RecorderSettingsTest, WhatItCannotUseIsRefused) {
    const ScratchDirectory directory;
    const vector<string> own_endpoints{string(own_endpoint)};

    EXPECT_FALSE(refused(directory, own_endpoints, test_settings()));
    EXPECT_TRUE(refused(directory, {"not an endpoint"}, test_settings()));
    EXPECT_TRUE(refused(directory, own_endpoints, {0ms, {}}));
    EXPECT_TRUE(refused(directory, own_endpoints, {-1ms, {}}));
    EXPECT_TRUE(refused(directory, own_endpoints, {derive_interval, {}, 0ms}));
    EXPECT_TRUE(refused(directory, own_endpoints, {derive_interval, {}, -1ms}));
    EXPECT_TRUE(refused(directory, own_endpoints, test_settings({0, 1})));
    EXPECT_TRUE(refused(directory, own_endpoints, test_settings({1, 0})));
    EXPECT_TRUE(refused(directory, own_endpoints, {derive_interval, {}, seek_entry_ttl, 0}));
}

TEST(RecorderSettingsTest, AStoreIsNeeded) {
    const ScratchDirectory directory;

    EXPECT_THROW((void)Recorder(nullptr, directory.database(), own_id(), {string(own_endpoint)},
                                test_settings()),
                 invalid_argument);
}

TEST(RecorderSettingsTest, ADatabaseThatCannotBeOpenedIsRefused) {
    const ScratchDirectory directory;
    const auto missing = directory.database().parent_path() / "missing" / "libranet.sqlite3";

    EXPECT_THROW((void)Recorder(make_shared<MemorySource>(), missing, own_id(),
                                {string(own_endpoint)}, test_settings()),
                 SqliteError);
}

TEST(RecorderEventTest, EachEventSaysWhatItHolds) {
    const auto list = list_of({{first, 'a'}, {second, 'b'}});
    const map<string, Source> sources{{string(first), Source::Observed}};
    const vector<Candidate> candidates{{node('a'), {string(first)}}};

    EXPECT_EQ(string(NodesReceived{list, sources}), "2 addresses, 1 not relayed");
    EXPECT_EQ(string(ConnectionOpened{node('a'), string(first)}),
              node('a').to_string() + " reached at " + string(first));
    EXPECT_EQ(string(ConnectionFailed{node('a'), string(first)}),
              node('a').to_string() + " not reached at " + string(first));
    EXPECT_EQ(string(NodesUpdated{list, list_of({{second, 'b'}})}), "2 entries, 1 new");
    EXPECT_EQ(string(CandidatesUpdated{candidates}), "1 candidates");
    EXPECT_EQ(string(SearchRequested{HashPrefix::parse("0123")}), "0123");
    EXPECT_EQ(string(SearchRequested{HashPrefix::parse("0123"), node('a'), 2}),
              "0123 from " + node('a').to_string() + ", to be passed on 2 more times");
    EXPECT_EQ(string(SeekUpdated{SeekList({node('a'), node('b')}, {})}),
              "2 identifiers, 0 prefixes");
}
