#include <gtest/gtest.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <iterator>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "eviction/Evictor.hpp"
#include "logger/Logger.hpp"
#include "msg/Channel.hpp"
#include "msg/Message.hpp"
#include "msg/tests/Fixtures.hpp"
#include "storage/DataAlreadyHeld.hpp"
#include "storage/DataDeleted.hpp"
#include "storage/DataNotStored.hpp"
#include "storage/DataShunned.hpp"
#include "storage/DataStored.hpp"
#include "storage/Departures.hpp"
#include "storage/HashPrefix.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"
#include "storage/StorageFull.hpp"
#include "storage/tests/Fixtures.hpp"
#include "types/Constants.hpp"
#include "types/Converter.hpp"

using eviction::Evictor;
using fixtures::KeptLog;
using fixtures::MemorySource;
using fixtures::ScratchDirectory;
using logger::Logger;
using msg::Channel;
using std::atomic;
using std::back_inserter;
using std::condition_variable;
using std::count_if;
using std::function;
using std::int64_t;
using std::invalid_argument;
using std::make_shared;
using std::make_unique;
using std::mutex;
using std::nullopt;
using std::optional;
using std::runtime_error;
using std::scoped_lock;
using std::shared_ptr;
using std::size_t;
using std::sort;
using std::string;
using std::transform;
using std::uintmax_t;
using std::unique_lock;
using std::unique_ptr;
using std::vector;
using std::chrono::milliseconds;
using std::chrono::steady_clock;
using std::filesystem::filesystem_error;
using std::this_thread::sleep_for;
using storage::DataAlreadyHeld;
using storage::DataDeleted;
using storage::DataNotStored;
using storage::DataShunned;
using storage::DataStored;
using storage::Departures;
using storage::HashPrefix;
using storage::IDataSource;
using storage::Identifier;
using storage::StorageFull;
using testing::Test;
using types::Converter;
using types::Megabyte;
using namespace std::chrono_literals;

// The tests only take what the evictor posts, from another file, so
// nothing here would make their messages' virtual to_string(), which
// next<>() casts to.
template class msg::Message<DataDeleted>;
template class msg::Message<Evictor::CandidatesRequested>;
template class msg::Message<Evictor::HandedOff>;
template class msg::Message<StorageFull>;

namespace {

using Candidates = Evictor::Candidates;
using CandidatesRequested = Evictor::CandidatesRequested;
using HandedOff = Evictor::HandedOff;
using Held = Evictor::Held;
using Settings = Evictor::Settings;
using Texts = vector<string>;

// How long a test waits for what the evictor posts. A wait ends as soon as
// it is posted, so only a failing test waits this long; it is generous
// because a sanitizer build, sharing a slow machine with other tests, can
// take far longer than a test run alone.
constexpr auto post_timeout = 5s;

// How long a test watches for what should not happen.
constexpr auto quiet_time = 50ms;

// How long what is stored is kept, and how long a request for a list goes
// unanswered before it may be asked again.
constexpr auto stored_grace = 10s;
constexpr auto candidates_timeout = 20s;

// How often the limits are checked in the tests of that, and in the others,
// which end before the first check.
constexpr auto short_interval = 10ms;
constexpr auto long_interval = 1h;

// The least free space the tests that limit it ask for, and what they have.
constexpr uintmax_t min_free_bytes = 10 * Megabyte;
constexpr uintmax_t free_bytes = 8 * Megabyte;

// The most the content held may take. One hand-off at a time aims 1 MiB
// short of it.
constexpr uintmax_t limit = 4 * Megabyte;

// How large the content the tests store is, as stored: with 1 MiB of
// headroom, three is as much as may be held, and one more is 1 MiB over.
constexpr size_t mebibyte = Megabyte;
constexpr size_t three_mebibytes = 3 * Megabyte;

// When the tests' clock starts.
constexpr auto start = Evictor::Clock::time_point(1'000'000s);

// What the evictor logs of its limits.
constexpr auto over_limits = "bytes over its limits, with nothing left to let go of";
constexpr auto within_limits = "Storage is back within its limits";
constexpr auto nothing_more = "Nothing more to let go of for now";

// The id of a node, or the identifier of content, whose hash is digit, over
// and over.
Identifier named(char digit) {
    return {"sha256", string(Identifier::longest_hash_digits(), digit)};
}

// This node's id.
Identifier own_id() {
    return named('0');
}

// The text of each of identifiers, in order.
Texts texts_of(const vector<Identifier>& identifiers) {
    Texts texts;

    transform(identifiers.begin(), identifiers.end(), back_inserter(texts),
              [](const Identifier& identifier) { return identifier.to_string(); });
    return texts;
}

// The text of the identifier of each digit, in order.
Texts texts_of(const string& digits) {
    Texts texts;

    transform(digits.begin(), digits.end(), back_inserter(texts),
              [](char digit) { return named(digit).to_string(); });
    return texts;
}

// The settings the tests start with: 4 MiB at most, held one hand-off at a
// time, with free space not limited.
Settings test_settings() {
    Settings settings;

    settings.max_storage_bytes = limit;
    settings.min_free_bytes = 0;
    settings.max_hand_offs = 1;
    settings.stored_grace_ms = stored_grace;
    settings.candidates_timeout_ms = candidates_timeout;
    settings.check_interval_ms = long_interval;
    return settings;
}

// The settings the tests start with, but that limit the free space, rather
// than what is held.
Settings free_space_settings() {
    auto settings = test_settings();

    settings.max_storage_bytes = nullopt;
    settings.min_free_bytes = min_free_bytes;
    return settings;
}

// A store that keeps what it is given in memory, for the evictor's thread
// and the test's at once.
class SharedSource : public IDataSource {
public:
    [[nodiscard]] bool has(const Identifier& identifier) const override;
    [[nodiscard]] optional<Data> get(const Identifier& identifier) const override;
    void put(const Identifier& identifier, const Data& body) const override;
    [[nodiscard]] bool remove(const Identifier& identifier) const override;
    [[nodiscard]] uintmax_t size() const override;
    [[nodiscard]] vector<Held> held() const override;
    [[nodiscard]] Identifiers starting_with(const HashPrefix& prefix) const override;
    // Has each removal call new_on_remove first.
    void set_on_remove(function<void(const Identifier&)> new_on_remove);

private:
    mutable mutex m_mutex;
    function<void(const Identifier&)> m_on_remove; // Guarded by m_mutex
    MemorySource m_source;                         // Guarded by m_mutex
};

bool SharedSource::has(const Identifier& identifier) const {
    const scoped_lock lock(m_mutex);

    return m_source.has(identifier);
}

optional<IDataSource::Data> SharedSource::get(const Identifier& identifier) const {
    const scoped_lock lock(m_mutex);

    return m_source.get(identifier);
}

void SharedSource::put(const Identifier& identifier, const Data& body) const {
    const scoped_lock lock(m_mutex);

    m_source.put(identifier, body);
}

bool SharedSource::remove(const Identifier& identifier) const {
    const scoped_lock lock(m_mutex);

    if (m_on_remove) {
        m_on_remove(identifier);
    }

    return m_source.remove(identifier);
}

void SharedSource::set_on_remove(function<void(const Identifier&)> new_on_remove) {
    const scoped_lock lock(m_mutex);

    m_on_remove = std::move(new_on_remove);
}

uintmax_t SharedSource::size() const {
    const scoped_lock lock(m_mutex);

    return m_source.size();
}

vector<IDataSource::Held> SharedSource::held() const {
    const scoped_lock lock(m_mutex);

    return m_source.held();
}

IDataSource::Identifiers SharedSource::starting_with(const HashPrefix& prefix) const {
    const scoped_lock lock(m_mutex);

    return m_source.starting_with(prefix);
}

// The peers, as a test sets them: which one takes what is offered, if any,
// which are connected, and whether hand-offs wait until the test lets them
// go on. It keeps what was offered.
class StandInPeers {
public:
    // What the evictor is given, which uses this, so this must outlive it.
    [[nodiscard]] Evictor::Peers for_evictor();
    void set_taker(optional<Identifier> new_taker);
    void set_connected(vector<Identifier> new_connected);
    // Has each hand-off throw.
    void fail();
    // Has each hand-off wait, until let_go().
    void hold();
    void let_go();
    // What was offered, sorted, once count were, or as many as were in
    // time. Hand-offs under way at once are offered in any order.
    [[nodiscard]] Texts offered(size_t count = 0);

private:
    mutex m_mutex;
    condition_variable m_changed;
    optional<Identifier> m_taker;   // Guarded by m_mutex
    vector<Identifier> m_connected; // Guarded by m_mutex
    bool m_failing = false;         // Guarded by m_mutex
    bool m_holding = false;         // Guarded by m_mutex
    Texts m_offered;                // Guarded by m_mutex

    [[nodiscard]] optional<Identifier> _hand_off(const Identifier& identifier);
};

Evictor::Peers StandInPeers::for_evictor() {
    return {
        [this](const Identifier& identifier) { return _hand_off(identifier); },
        [this] {
        const scoped_lock lock(m_mutex);

        return m_connected;
    },
    };
}

void StandInPeers::set_taker(optional<Identifier> new_taker) {
    const scoped_lock lock(m_mutex);

    m_taker = std::move(new_taker);
}

void StandInPeers::set_connected(vector<Identifier> new_connected) {
    const scoped_lock lock(m_mutex);

    m_connected = std::move(new_connected);
}

void StandInPeers::fail() {
    const scoped_lock lock(m_mutex);

    m_failing = true;
}

void StandInPeers::hold() {
    const scoped_lock lock(m_mutex);

    m_holding = true;
}

void StandInPeers::let_go() {
    {
        const scoped_lock lock(m_mutex);

        m_holding = false;
    }

    m_changed.notify_all();
}

Texts StandInPeers::offered(size_t count) {
    unique_lock lock(m_mutex);

    (void)m_changed.wait_for(lock, post_timeout,
                             [this, count] { return m_offered.size() >= count; });

    auto offered = m_offered;

    sort(offered.begin(), offered.end());
    return offered;
}

optional<Identifier> StandInPeers::_hand_off(const Identifier& identifier) {
    unique_lock lock(m_mutex);

    m_offered.push_back(identifier.to_string());
    m_changed.notify_all();
    m_changed.wait(lock, [this] { return !m_holding; });

    if (m_failing) {
        throw runtime_error("The peers could not be asked");
    }

    return m_taker;
}

// An evictor of the test's settings, with a store, peers, free space, and a
// clock of the test's own, and channels that take what it posts, made
// before it so that they take all of it.
class EvictorTest : public Test {
protected:
    void TearDown() override;
    // Starts the evictor, with settings.
    void start_evicting(const Settings& settings = test_settings());
    // Puts the content of digit in the store, without posting it.
    void hold(char digit);
    // Puts the content of digit in the store, and posts it as stored,
    // taking size bytes.
    void store(char digit, size_t size);
    // Posts the content of digit as what could not be stored.
    static void fail_to_store(char digit);
    // Posts the content of digit as shunned.
    static void shun(char digit);
    // Starts the evictor with settings, holding the content of a, 3 MiB,
    // which it counts as it starts; then stores the content of b, 1 MiB,
    // which is 1 MiB over what the test settings hold, with the headroom.
    void go_over(const Settings& settings = test_settings());
    // Answers with objects, as stats::Recorder would, each put in the store.
    void answer(const vector<Held>& objects) const;
    // Moves the clock on, which the evictor's thread reads.
    void advance(milliseconds duration) noexcept;
    // The next request, hand-off, or deletion posted, or whether storage is
    // next said to be full. Throws std::runtime_error if none is posted in
    // time.
    [[nodiscard]] CandidatesRequested next_request();
    [[nodiscard]] HandedOff next_handed_off();
    [[nodiscard]] DataDeleted next_deleted();
    [[nodiscard]] bool next_full();
    // Whether no request, or no deletion, is posted for a while, or nothing of
    // storage being full.
    [[nodiscard]] bool no_request();
    [[nodiscard]] bool none_deleted();
    [[nodiscard]] bool no_full();
    // The store, the peers, and the bytes free, that the evictor is given.
    [[nodiscard]] SharedSource& store() noexcept;
    [[nodiscard]] StandInPeers& stand_in() noexcept;
    void set_free_bytes(uintmax_t new_free_bytes) noexcept;
    // What the evictor says it is handing off.
    [[nodiscard]] const Departures& departures() const noexcept;
    // Whether the content of digit is no longer departing, once it is not, or
    // the wait for that ends.
    [[nodiscard]] bool stays(char digit) const;

private:
    shared_ptr<SharedSource> m_store = make_shared<SharedSource>();
    Departures::Ptr m_departures = make_shared<Departures>();
    StandInPeers m_peers;
    atomic<uintmax_t> m_free_bytes{0};
    Channel m_requests{CandidatesRequested::name};
    Channel m_handed_off{HandedOff::name};
    Channel m_deleted{DataDeleted::name};
    Channel m_full{StorageFull::name};
    atomic<int64_t> m_elapsed_milliseconds{0};
    unique_ptr<Evictor> m_evictor;
};

// The hand-offs under way end before the evictor waits for them.
void EvictorTest::TearDown() {
    m_peers.let_go();
    m_evictor.reset();
}

void EvictorTest::start_evicting(const Settings& settings) {
    m_evictor = make_unique<Evictor>(
        own_id(), m_store, m_departures, m_peers.for_evictor(),
        [this] { return m_free_bytes.load(); }, settings,
        [this] { return start + milliseconds(m_elapsed_milliseconds); });
}

void EvictorTest::hold(char digit) {
    m_store->put(named(digit), Converter::bytes_of(string(1, digit)));
}

void EvictorTest::store(char digit, size_t size) {
    hold(digit);
    Channel::post(DataStored::name, DataStored{named(digit), nullopt, size});
}

void EvictorTest::fail_to_store(char digit) {
    Channel::post(DataNotStored{named(digit)});
}

void EvictorTest::shun(char digit) {
    Channel::post(DataShunned{named(digit)});
}

void EvictorTest::go_over(const Settings& settings) {
    m_store->put(named('a'), IDataSource::Data(three_mebibytes));
    start_evicting(settings);
    store('b', mebibyte);
}

void EvictorTest::answer(const vector<Held>& objects) const {
    for (const auto& object : objects) {
        m_store->put(object.identifier, Converter::bytes_of("content"));
    }

    Channel::post(Candidates::name, Candidates{objects});
}

void EvictorTest::advance(milliseconds duration) noexcept {
    m_elapsed_milliseconds += duration.count();
}

CandidatesRequested EvictorTest::next_request() {
    auto posted = m_requests.next<CandidatesRequested>(post_timeout);

    if (!posted) {
        throw runtime_error("No request was posted");
    }

    return std::move(*posted);
}

HandedOff EvictorTest::next_handed_off() {
    auto posted = m_handed_off.next<HandedOff>(post_timeout);

    if (!posted) {
        throw runtime_error("No hand-off ended");
    }

    return std::move(*posted);
}

DataDeleted EvictorTest::next_deleted() {
    auto posted = m_deleted.next<DataDeleted>(post_timeout);

    if (!posted) {
        throw runtime_error("Nothing was deleted");
    }

    return std::move(*posted);
}

bool EvictorTest::next_full() {
    const auto posted = m_full.next<StorageFull>(post_timeout);

    if (!posted) {
        throw runtime_error("Storage was not said to be full or not");
    }

    return posted->full;
}

bool EvictorTest::no_request() {
    return !m_requests.next<CandidatesRequested>(quiet_time);
}

bool EvictorTest::none_deleted() {
    return !m_deleted.next<DataDeleted>(quiet_time);
}

bool EvictorTest::no_full() {
    return !m_full.next<StorageFull>(quiet_time);
}

SharedSource& EvictorTest::store() noexcept {
    return *m_store;
}

StandInPeers& EvictorTest::stand_in() noexcept {
    return m_peers;
}

void EvictorTest::set_free_bytes(uintmax_t new_free_bytes) noexcept {
    m_free_bytes = new_free_bytes;
}

const Departures& EvictorTest::departures() const noexcept {
    return *m_departures;
}

bool EvictorTest::stays(char digit) const {
    const auto deadline = steady_clock::now() + post_timeout;

    while (m_departures->includes(named(digit)) && steady_clock::now() < deadline) {
        sleep_for(1ms);
    }

    return !m_departures->includes(named(digit));
}

// An evictor that is to keep free space, and what it logs. Each check is made
// by a failed write.
class EvictorLogTest : public EvictorTest {
protected:
    void SetUp() override;
    // Checks with new_free_bytes free, and answers the request that follows,
    // as it does while short of the headroom, with nothing to let go of. Waits
    // for the evictor to take the answer in, as that reads the bytes free.
    void check_with_nothing_to_let_go_of(uintmax_t new_free_bytes);
    // Whether count lines logged at level hold text, once that many do, or
    // the wait for that ends.
    [[nodiscard]] bool logged(size_t count, const string& level, const string& text) const;

private:
    KeptLog m_log;
    size_t m_answers = 0;

    [[nodiscard]] size_t _count(const string& level, const string& text) const;
};

void EvictorLogTest::SetUp() {
    Logger::reset_levels(Logger::Level::Debug);
    start_evicting(free_space_settings());
}

void EvictorLogTest::check_with_nothing_to_let_go_of(uintmax_t new_free_bytes) {
    set_free_bytes(new_free_bytes);
    fail_to_store('a');
    (void)next_request();
    answer({});
    ++m_answers;
    ASSERT_TRUE(logged(m_answers, "", "to let go of"));
}

bool EvictorLogTest::logged(size_t count, const string& level, const string& text) const {
    const auto deadline = steady_clock::now() + post_timeout;

    while (_count(level, text) < count && steady_clock::now() < deadline) {
        sleep_for(1ms);
    }

    return _count(level, text) == count;
}

size_t EvictorLogTest::_count(const string& level, const string& text) const {
    const auto lines = m_log.lines();

    return static_cast<size_t>(
        count_if(lines.begin(), lines.end(), [&level, &text](const string& line) {
        return string::npos != line.find(level) && string::npos != line.find(text);
    }));
}

// Whether an Evictor refuses settings, or what it is given, as invalid.
bool refused(const Settings& settings, IDataSource::Ptr store = make_shared<SharedSource>(),
             Evictor::Peers peers = {
                 [](const Identifier&) { return nullopt; },
                 [] { return vector<Identifier>(); },
             },
             Evictor::FreeSpace free_space = [] { return uintmax_t{0}; },
             Evictor::ClockFunction clock = &Evictor::Clock::now,
             Departures::Ptr departures = make_shared<Departures>()) {
    try {
        (void)Evictor(own_id(), std::move(store), std::move(departures), std::move(peers),
                      std::move(free_space), settings, std::move(clock));
    } catch (const invalid_argument&) {
        return true;
    }

    return false;
}

} // namespace

TEST_F(EvictorTest, WithinItsLimitsItAsksForNothing) {
    start_evicting();
    store('a', three_mebibytes);

    EXPECT_TRUE(no_request());
}

TEST_F(EvictorTest, OverItsLimitItAsksForWhatToLetGoOfFirst) {
    stand_in().set_connected({named('9')});
    go_over();

    const auto request = next_request();

    EXPECT_EQ(request.bytes, Megabyte);
    EXPECT_EQ(texts_of(request.exclude), texts_of("90b"));
}

TEST_F(EvictorTest, TooLittleFreeSpaceIsLetGoOfToo) {
    set_free_bytes(free_bytes);
    start_evicting(free_space_settings());
    store('a', 1);

    EXPECT_EQ(next_request().bytes, 3 * Megabyte);
}

// As on a disk too full for anything to be stored.
TEST_F(EvictorTest, TooLittleFreeSpaceIsLetGoOfThoughNothingIsStored) {
    auto settings = free_space_settings();

    settings.check_interval_ms = short_interval;
    set_free_bytes(free_bytes);
    start_evicting(settings);

    EXPECT_EQ(next_request().bytes, 3 * Megabyte);
}

TEST_F(EvictorTest, AFailedWriteChecksItsLimitsAtOnce) {
    set_free_bytes(free_bytes);
    start_evicting(free_space_settings());
    fail_to_store('a');

    EXPECT_EQ(next_request().bytes, 3 * Megabyte);
}

TEST_F(EvictorTest, WithinItsLimitsAFailedWriteAsksForNothing) {
    start_evicting();
    fail_to_store('a');

    EXPECT_TRUE(no_request());
}

TEST_F(EvictorTest, WhatIsHeldIsCountedAsItStarts) {
    store().put(named('a'), IDataSource::Data(limit));
    start_evicting();
    store('b', 0);

    EXPECT_EQ(next_request().bytes, Megabyte);
}

TEST_F(EvictorTest, WhatAPeerTookIsDeleted) {
    stand_in().set_taker(named('9'));
    go_over();
    (void)next_request();
    answer({{named('c'), three_mebibytes}});

    const auto deleted = next_deleted();

    EXPECT_EQ(deleted.identifier.to_string(), named('c').to_string());
    EXPECT_EQ(deleted.size, three_mebibytes);
    EXPECT_FALSE(store().has(named('c')));
    EXPECT_EQ(stand_in().offered(), texts_of("c"));
}

TEST_F(EvictorTest, WhatNoPeerTookIsKeptAndHoldsOffMoreUntilTheNextStore) {
    go_over();
    (void)next_request();
    answer({{named('c'), mebibyte}, {named('d'), mebibyte}});

    EXPECT_FALSE(next_handed_off().holder.has_value());
    EXPECT_TRUE(none_deleted());
    EXPECT_TRUE(store().has(named('c')));
    EXPECT_EQ(stand_in().offered(), texts_of("c"));

    store('e', 1);

    EXPECT_EQ(stand_in().offered(2), texts_of("cd"));
}

TEST_F(EvictorTest, WhatNoPeerTookHoldsOffMoreOnlyUntilTheNextCheck) {
    auto settings = test_settings();

    settings.check_interval_ms = short_interval;
    go_over(settings);
    (void)next_request();
    answer({{named('c'), mebibyte}, {named('d'), mebibyte}});

    EXPECT_EQ(stand_in().offered(2), texts_of("cd"));
}

TEST_F(EvictorTest, WhatNoPeerTookHoldsOffMoreOnlyUntilTheNextFailedWrite) {
    go_over();
    (void)next_request();
    answer({{named('c'), mebibyte}, {named('d'), mebibyte}});
    (void)next_handed_off();
    // So that the hand-off's end is taken in before the failed write.
    EXPECT_TRUE(none_deleted());
    fail_to_store('e');

    EXPECT_EQ(stand_in().offered(2), texts_of("cd"));
}

// With two at once, 2 MiB of headroom: a list that comes while hand-offs are
// held off waits for the next store too.
TEST_F(EvictorTest, AListThatComesWhileHeldOffWaitsForTheNextStore) {
    auto settings = test_settings();

    settings.max_hand_offs = 2;
    stand_in().hold();
    go_over(settings);
    (void)next_request();
    answer({{named('c'), 1}});
    (void)stand_in().offered(1);
    store('d', 1);

    EXPECT_EQ(texts_of(next_request().exclude), texts_of("0cbd"));

    stand_in().let_go();
    (void)next_handed_off();
    answer({{named('e'), mebibyte}});

    EXPECT_TRUE(none_deleted());
    EXPECT_EQ(stand_in().offered(), texts_of("c"));

    store('f', 1);

    EXPECT_EQ(stand_in().offered(2), texts_of("ce"));
}

TEST_F(EvictorTest, ContentGoneWhenAPeerTookItIsPostedAsDeleted) {
    stand_in().set_taker(named('9'));
    stand_in().hold();
    go_over();
    (void)next_request();
    answer({{named('c'), mebibyte}});
    (void)stand_in().offered(1);
    (void)store().remove(named('c'));
    stand_in().let_go();

    EXPECT_EQ(next_deleted().identifier.to_string(), named('c').to_string());
}

TEST_F(EvictorTest, AHandOffThatFailsTookItToNoPeer) {
    stand_in().fail();
    go_over();
    (void)next_request();
    answer({{named('c'), mebibyte}});

    EXPECT_FALSE(next_handed_off().holder.has_value());
    EXPECT_TRUE(none_deleted());
    EXPECT_TRUE(store().has(named('c')));
}

// An upload of it is refused until then, as a peer handing it off here would
// delete its own copy too.
TEST_F(EvictorTest, WhatAPeerTookIsDepartingFromItsOfferUntilItIsDeleted) {
    atomic<bool> was_departing{false};

    store().set_on_remove([this, &was_departing](const Identifier& identifier) {
        was_departing = departures().includes(identifier);
    });
    stand_in().set_taker(named('9'));
    stand_in().hold();
    go_over();
    (void)next_request();
    answer({{named('c'), mebibyte}});
    (void)stand_in().offered(1);

    EXPECT_TRUE(departures().includes(named('c')));

    stand_in().let_go();
    (void)next_deleted();

    EXPECT_TRUE(was_departing);
    EXPECT_TRUE(stays('c'));
}

TEST_F(EvictorTest, WhatNoPeerTookIsNoLongerDeparting) {
    stand_in().hold();
    go_over();
    (void)next_request();
    answer({{named('c'), mebibyte}});
    (void)stand_in().offered(1);

    EXPECT_TRUE(departures().includes(named('c')));

    stand_in().let_go();

    EXPECT_TRUE(stays('c'));
    EXPECT_TRUE(store().has(named('c')));
}

TEST_F(EvictorTest, WhatCouldNotBeDeletedIsNoLongerDeparting) {
    store().set_on_remove([](const Identifier&) { throw runtime_error("Not deleted"); });
    stand_in().set_taker(named('9'));
    stand_in().hold();
    go_over();
    (void)next_request();
    answer({{named('c'), mebibyte}});
    (void)stand_in().offered(1);

    EXPECT_TRUE(departures().includes(named('c')));

    stand_in().let_go();

    EXPECT_TRUE(stays('c'));
}

// A peer told so may have deleted its own copy.
TEST_F(EvictorTest, WhatWasSaidToBeHeldIsKeptForItsGrace) {
    stand_in().set_taker(named('9'));
    go_over();
    (void)next_request();
    Channel::post(DataAlreadyHeld{named('c')});
    answer({{named('c'), mebibyte}, {named('d'), mebibyte}});

    EXPECT_EQ(next_deleted().identifier.to_string(), named('d').to_string());
    EXPECT_EQ(stand_in().offered(), texts_of("d"));

    advance(stored_grace);
    store('e', mebibyte);
    (void)next_request();
    answer({{named('c'), mebibyte}});

    EXPECT_EQ(next_deleted().identifier.to_string(), named('c').to_string());
}

TEST_F(EvictorTest, KeysAndWhatIsWithinItsGraceArePassedOver) {
    stand_in().set_connected({named('9')});
    stand_in().set_taker(named('8'));
    go_over();
    (void)next_request();
    answer({
        {own_id(), mebibyte},
        {named('9'), mebibyte},
        {named('b'), mebibyte},
        {named('c'), mebibyte},
    });

    EXPECT_EQ(next_deleted().identifier.to_string(), named('c').to_string());
    EXPECT_EQ(stand_in().offered(), texts_of("c"));
    EXPECT_TRUE(store().has(own_id()));
    EXPECT_TRUE(store().has(named('9')));
    EXPECT_TRUE(store().has(named('b')));
}

TEST_F(EvictorTest, WhatWasStoredIsLetGoOfOnceItsGraceIsOver) {
    stand_in().set_taker(named('9'));
    go_over();
    (void)next_request();
    advance(stored_grace);
    answer({{named('b'), mebibyte}});

    EXPECT_EQ(next_deleted().identifier.to_string(), named('b').to_string());
}

// With no grace, what an event stores is still neither listed nor offered as
// that event is handled.
TEST_F(EvictorTest, WhatWasJustStoredIsKeptEvenWithNoGrace) {
    auto settings = test_settings();

    settings.stored_grace_ms = 0ms;
    go_over(settings);

    EXPECT_EQ(texts_of(next_request().exclude), texts_of("0b"));

    answer({{named('c'), mebibyte}, {named('d'), mebibyte}});
    (void)next_handed_off();
    store('d', 1);

    EXPECT_EQ(texts_of(next_request().exclude), texts_of("0d"));
    EXPECT_EQ(stand_in().offered(), texts_of("c"));
}

TEST_F(EvictorTest, AKeyConnectedMeanwhileIsNotDeleted) {
    stand_in().set_taker(named('8'));
    stand_in().hold();
    go_over();
    (void)next_request();
    answer({{named('c'), mebibyte}});
    (void)stand_in().offered(1);
    stand_in().set_connected({named('c')});
    stand_in().let_go();

    EXPECT_EQ(next_handed_off().holder.value_or(own_id()).to_string(), named('8').to_string());
    EXPECT_TRUE(none_deleted());
    EXPECT_TRUE(store().has(named('c')));
}

// With two at once, 2 MiB of headroom: 5 MiB held is 3 MiB over, which
// three of the objects listed free.
TEST_F(EvictorTest, NoMoreAreHandedOffAtOnceThanMayBeNorMoreThanAreNeeded) {
    constexpr size_t five_mebibytes = 5 * Megabyte;
    auto settings = test_settings();

    settings.max_hand_offs = 2;
    stand_in().set_taker(named('9'));
    stand_in().hold();
    start_evicting(settings);
    store('a', five_mebibytes);
    (void)next_request();
    answer({
        {named('c'), mebibyte},
        {named('d'), mebibyte},
        {named('e'), mebibyte},
        {named('f'), mebibyte},
    });

    EXPECT_EQ(stand_in().offered(2), texts_of("cd"));
    EXPECT_TRUE(none_deleted());
    EXPECT_EQ(stand_in().offered(), texts_of("cd"));

    stand_in().let_go();

    EXPECT_EQ(stand_in().offered(3), texts_of("cde"));
    (void)next_deleted();
    (void)next_deleted();
    (void)next_deleted();
    EXPECT_TRUE(none_deleted());
    EXPECT_EQ(stand_in().offered(), texts_of("cde"));
}

TEST_F(EvictorTest, ItAsksAgainOnceTheListRunsOut) {
    stand_in().set_taker(named('9'));
    go_over();
    (void)next_request();
    answer({{named('c'), 1}});
    (void)next_deleted();

    EXPECT_EQ(next_request().bytes, Megabyte - 1);
}

TEST_F(EvictorTest, AnEmptyListWaitsForTheNextStore) {
    go_over();
    (void)next_request();
    answer({});

    EXPECT_TRUE(no_request());

    store('c', 1);

    EXPECT_EQ(next_request().bytes, Megabyte + 1);
}

TEST_F(EvictorTest, AListAskedForIsAskedForAgainOnlyOnceOverdue) {
    go_over();
    (void)next_request();
    store('c', 1);

    EXPECT_TRUE(no_request());

    advance(candidates_timeout);
    store('d', 1);

    EXPECT_NO_THROW((void)next_request());
}

TEST_F(EvictorTest, WhatIsNoLongerHeldIsPostedAsDeleted) {
    go_over();
    (void)next_request();
    Channel::post(Candidates::name, Candidates{{{named('c'), mebibyte}}});

    const auto deleted = next_deleted();

    EXPECT_EQ(deleted.identifier.to_string(), named('c').to_string());
    EXPECT_EQ(deleted.size, mebibyte);
    EXPECT_TRUE(stand_in().offered().empty());
}

// Even within its limits, and its grace.
TEST_F(EvictorTest, WhatIsShunnedIsDeletedAtOnceAndOfferedToNoPeer) {
    start_evicting();
    store('a', 1);
    shun('a');

    const auto deleted = next_deleted();

    EXPECT_EQ(deleted.identifier.to_string(), named('a').to_string());
    EXPECT_EQ(deleted.size, 1U);
    EXPECT_FALSE(store().has(named('a')));
    EXPECT_TRUE(stand_in().offered().empty());
}

TEST_F(EvictorTest, WhatIsShunnedButNotHeldIsNotPostedAsDeleted) {
    start_evicting();
    hold('b');
    shun('a');
    shun('b');

    EXPECT_EQ(next_deleted().identifier.to_string(), named('b').to_string());
    EXPECT_TRUE(none_deleted());
}

TEST_F(EvictorTest, KeysAreKeptThoughShunned) {
    stand_in().set_connected({named('9')});
    store().put(own_id(), Converter::bytes_of("key"));
    hold('9');
    hold('a');
    start_evicting();
    shun('0');
    shun('9');
    shun('a');

    EXPECT_EQ(next_deleted().identifier.to_string(), named('a').to_string());
    EXPECT_TRUE(none_deleted());
    EXPECT_TRUE(store().has(own_id()));
    EXPECT_TRUE(store().has(named('9')));
}

TEST_F(EvictorTest, StorageIsNoLongerFullOnceEnoughIsShunned) {
    go_over();

    EXPECT_FALSE(next_full());
    EXPECT_TRUE(next_full());

    shun('a');

    EXPECT_FALSE(next_full());
}

// What comes of its hand-off neither deletes it nor counts it again.
TEST_F(EvictorTest, WhatIsShunnedWhileHandedOffIsDeletedOnlyOnce) {
    stand_in().set_taker(named('9'));
    stand_in().hold();
    go_over();
    (void)next_request();
    hold('c');
    Channel::post(Candidates{{{named('c'), mebibyte}}});
    (void)stand_in().offered(1);
    shun('c');

    EXPECT_EQ(next_deleted().size, 1U);
    EXPECT_TRUE(stays('c'));
    EXPECT_EQ(next_request().bytes, Megabyte - 1);

    stand_in().let_go();
    (void)next_handed_off();

    EXPECT_TRUE(none_deleted());

    answer({});
    store('d', 1);

    EXPECT_EQ(next_request().bytes, Megabyte);
}

TEST_F(EvictorTest, WhatIsShunnedIsTakenOffTheList) {
    stand_in().set_taker(named('9'));
    stand_in().hold();
    go_over();
    (void)next_request();
    hold('c');
    hold('d');
    Channel::post(Candidates{{{named('c'), 1}, {named('d'), mebibyte}}});
    (void)stand_in().offered(1);
    shun('d');

    EXPECT_EQ(next_deleted().identifier.to_string(), named('d').to_string());

    stand_in().let_go();

    EXPECT_EQ(next_deleted().identifier.to_string(), named('c').to_string());
    EXPECT_EQ(next_request().bytes, Megabyte - 2);
    EXPECT_TRUE(none_deleted());
    EXPECT_EQ(stand_in().offered(), texts_of("c"));
}

// The list may have been made before the deletion was heard of.
TEST_F(EvictorTest, WhatIsShunnedWhileAListIsAwaitedIsPassedOverInIt) {
    go_over();
    (void)next_request();
    hold('c');
    shun('c');
    (void)next_deleted();
    Channel::post(Candidates{{{named('c'), mebibyte}}});

    EXPECT_EQ(next_request().bytes, Megabyte - 1);
    EXPECT_TRUE(none_deleted());
}

TEST_F(EvictorTest, AnEventOfAnotherKindUnderItsNamesIsLetGo) {
    start_evicting();
    Channel::post(DataStored::name, string("not content stored"));
    store('a', three_mebibytes);
    store('b', mebibyte);

    EXPECT_EQ(next_request().bytes, Megabyte);
}

TEST_F(EvictorTest, AsItStartsItSaysThatStorageWithRoomForOneMoreIsNotFull) {
    store().put(named('a'), IDataSource::Data(three_mebibytes));
    start_evicting();

    EXPECT_FALSE(next_full());
    EXPECT_TRUE(no_full());
}

TEST_F(EvictorTest, AsItStartsItSaysThatStorageWithNoRoomForOneMoreIsFull) {
    store().put(named('a'), IDataSource::Data(three_mebibytes + 1));
    start_evicting();

    EXPECT_TRUE(next_full());
    EXPECT_TRUE(no_full());
}

TEST_F(EvictorTest, StorageWithNoLimitsIsNotFull) {
    auto settings = test_settings();

    settings.max_storage_bytes = nullopt;
    start_evicting(settings);

    EXPECT_FALSE(next_full());
}

TEST_F(EvictorTest, StorageIsSaidToBeFullOnlyOnceItIs) {
    start_evicting();

    EXPECT_FALSE(next_full());

    store('a', three_mebibytes);

    EXPECT_TRUE(no_full());

    store('b', 1);

    EXPECT_TRUE(next_full());

    store('c', 1);

    EXPECT_TRUE(no_full());
}

TEST_F(EvictorTest, StorageIsNoLongerFullOnceEnoughIsDeleted) {
    stand_in().set_taker(named('9'));
    go_over();

    EXPECT_FALSE(next_full());
    EXPECT_TRUE(next_full());

    (void)next_request();
    answer({{named('c'), mebibyte}});

    EXPECT_FALSE(next_full());
}

TEST_F(EvictorTest, FreeSpaceIsCheckedForStorageBeingFullThoughNothingIsStored) {
    auto settings = free_space_settings();

    settings.check_interval_ms = short_interval;
    set_free_bytes(min_free_bytes + mebibyte);
    start_evicting(settings);

    EXPECT_FALSE(next_full());

    set_free_bytes(min_free_bytes + mebibyte - 1);

    EXPECT_TRUE(next_full());
    EXPECT_TRUE(no_full());

    set_free_bytes(min_free_bytes + mebibyte);

    EXPECT_FALSE(next_full());
}

TEST_F(EvictorLogTest, WarnsOnceWhileOverItsLimitsWithNothingToLetGoOf) {
    check_with_nothing_to_let_go_of(free_bytes);
    check_with_nothing_to_let_go_of(free_bytes);
    check_with_nothing_to_let_go_of(free_bytes);

    EXPECT_TRUE(logged(2, "DBG", over_limits));
    EXPECT_TRUE(logged(1, "WRN", over_limits));
}

// Short of the headroom it aims for, it is still within its limits.
TEST_F(EvictorLogTest, SaysOnceThatItIsBackWithinItsLimits) {
    check_with_nothing_to_let_go_of(free_bytes);
    check_with_nothing_to_let_go_of(min_free_bytes);
    check_with_nothing_to_let_go_of(min_free_bytes);

    EXPECT_TRUE(logged(2, "DBG", nothing_more));
    EXPECT_TRUE(logged(1, "NFO", within_limits));
}

TEST_F(EvictorLogTest, SaysItIsBackThoughNoListIsAskedFor) {
    check_with_nothing_to_let_go_of(free_bytes);
    set_free_bytes(2 * min_free_bytes);
    fail_to_store('a');

    EXPECT_TRUE(logged(1, "NFO", within_limits));
}

TEST_F(EvictorLogTest, WarnsAgainOnceItWasBackWithinItsLimits) {
    check_with_nothing_to_let_go_of(free_bytes);
    check_with_nothing_to_let_go_of(min_free_bytes);
    check_with_nothing_to_let_go_of(free_bytes);

    EXPECT_TRUE(logged(2, "WRN", over_limits));
}

TEST_F(EvictorLogTest, NeverOverItsLimitsItDoesNotSayItIsBack) {
    check_with_nothing_to_let_go_of(min_free_bytes);

    EXPECT_TRUE(logged(1, "DBG", nothing_more));
    EXPECT_TRUE(logged(0, "NFO", within_limits));
}

TEST(EvictorSettingsTest, WhatItCannotUseIsRefused) {
    auto settings = test_settings();

    EXPECT_FALSE(refused(settings));
    settings.max_hand_offs = 0;
    EXPECT_TRUE(refused(settings));
    settings = test_settings();
    settings.stored_grace_ms = -1ms;
    EXPECT_TRUE(refused(settings));
    settings = test_settings();
    settings.candidates_timeout_ms = 0ms;
    EXPECT_TRUE(refused(settings));
    settings = test_settings();
    settings.check_interval_ms = 0ms;
    EXPECT_TRUE(refused(settings));
}

TEST(EvictorSettingsTest, WhatItIsGivenMustBeThere) {
    const auto none = [](const Identifier&) { return optional<Identifier>(); };
    const auto nobody = [] { return vector<Identifier>(); };

    EXPECT_TRUE(refused(test_settings(), nullptr));
    EXPECT_TRUE(refused(test_settings(), make_shared<SharedSource>(), {nullptr, nobody}));
    EXPECT_TRUE(refused(test_settings(), make_shared<SharedSource>(), {none, nullptr}));
    EXPECT_TRUE(
        refused(test_settings(), make_shared<SharedSource>(), {none, nobody}, nullptr));
    EXPECT_TRUE(refused(test_settings(), make_shared<SharedSource>(), {none, nobody},
                        [] { return uintmax_t{0}; }, nullptr));
    EXPECT_TRUE(refused(test_settings(), make_shared<SharedSource>(), {none, nobody},
                        [] { return uintmax_t{0}; }, &Evictor::Clock::now, nullptr));
}

TEST(EvictorFreeSpaceTest, IsWhatTheFileSystemHasFree) {
    const ScratchDirectory directory;
    const auto free_space = Evictor::free_space_in(directory.path());

    EXPECT_GT(free_space(), 0U);
    EXPECT_THROW((void)Evictor::free_space_in(directory.path() / "missing")(),
                 filesystem_error);
}

TEST(EvictorEventTest, EachEventSaysWhatItHolds) {
    constexpr uintmax_t bytes = 5;

    EXPECT_EQ(string(CandidatesRequested{bytes, {named('a')}}), "5 bytes, 1 left out");
    EXPECT_EQ(string(Candidates{{{named('a'), 1}, {named('b'), 2}}}), "2 objects");
    EXPECT_EQ(string(HandedOff{{named('a'), 1}, named('9')}),
              named('a').to_string() + " taken by " + named('9').to_string());
    EXPECT_EQ(string(HandedOff{{named('a'), 1}, nullopt}),
              named('a').to_string() + " taken by no peer");
}
