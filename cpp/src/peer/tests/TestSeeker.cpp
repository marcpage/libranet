#include <gtest/gtest.h>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <functional>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "msg/Channel.hpp"
#include "peer/Fetch.hpp"
#include "peer/Seeker.hpp"
#include "stats/Recorder.hpp"
#include "storage/DataNotFound.hpp"
#include "storage/HashPrefix.hpp"
#include "storage/Identifier.hpp"
#include "storage/tests/Fixtures.hpp"

using fixtures::MemorySource;
using msg::Channel;
using peer::Fetch;
using peer::Seeker;
using stats::Recorder;
using std::condition_variable;
using std::invalid_argument;
using std::make_shared;
using std::make_unique;
using std::mutex;
using std::scoped_lock;
using std::size_t;
using std::string;
using std::unique_lock;
using std::unique_ptr;
using std::vector;
using std::chrono::milliseconds;
using std::chrono::seconds;
using std::chrono::steady_clock;
using std::this_thread::sleep_for;
using storage::DataNotFound;
using storage::HashPrefix;
using storage::Identifier;
using testing::Test;
using namespace std::chrono_literals;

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

} // namespace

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
