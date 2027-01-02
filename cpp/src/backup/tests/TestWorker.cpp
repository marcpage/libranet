#include <gtest/gtest.h>
#include <atomic>
#include <chrono>
#include <deque>
#include <future>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "backup/Worker.hpp"
#include "msg/tests/Fixtures.hpp"

using backup::Worker;
using fixtures::KeptLog;
using std::async;
using std::atomic;
using std::deque;
using std::future_status;
using std::invalid_argument;
using std::launch;
using std::make_unique;
using std::mutex;
using std::promise;
using std::runtime_error;
using std::scoped_lock;
using std::string;
using std::vector;
using std::chrono::hours;
using std::this_thread::sleep_for;
using namespace std::chrono_literals;

namespace {

// How long a test waits for the worker to get somewhere. A wait ends as soon
// as it does, so only a failing test waits this long; it is generous because a
// sanitizer build, sharing a slow machine with other tests, can take far
// longer than a test run alone.
constexpr auto worker_timeout = 5s;

// How long a test watches for what should not happen, and how far off work is
// that a test waits for.
constexpr auto quiet_time = 20ms;

// Longer than any test runs.
constexpr auto far_off = hours(1);

template<typename Predicate>
bool wait_until(Predicate predicate) {
    const auto deadline = Worker::Clock::now() + worker_timeout;

    while (Worker::Clock::now() < deadline) {
        if (predicate()) {
            return true;
        }

        sleep_for(1ms);
    }

    return predicate();
}

// Gives out the work it holds, in order, and then says when to ask again.
class Queue {
public:
    explicit Queue(Worker::Due due = {})
        : m_due(due) {}

    void add(Worker::Work work) {
        const scoped_lock lock(m_mutex);

        m_work.push_back(std::move(work));
    }

    Worker::Next next() {
        const scoped_lock lock(m_mutex);

        ++m_asked;

        if (m_work.empty()) {
            return m_due;
        }

        auto work = std::move(m_work.front());

        m_work.pop_front();
        return work;
    }

    [[nodiscard]] int asked() const {
        return m_asked;
    }

private:
    Worker::Due m_due;
    mutex m_mutex;
    deque<Worker::Work> m_work; // Guarded by m_mutex
    atomic<int> m_asked{0};
};

} // namespace

TEST(WorkerTest, DoesEachPieceInTurn) {
    vector<int> done;
    promise<void> finished;
    Queue queue;

    queue.add([&done] { done.push_back(1); });
    queue.add([&done] { done.push_back(2); });
    queue.add([&finished] { finished.set_value(); });

    const Worker worker([&queue] { return queue.next(); });

    ASSERT_EQ(finished.get_future().wait_for(worker_timeout), future_status::ready);
    EXPECT_EQ(done, (vector<int>{1, 2}));
}

TEST(WorkerTest, AsksAgainWhenTheNextIsDue) {
    const auto due = Worker::Clock::now() + quiet_time;
    promise<Worker::Clock::time_point> asked_again;
    auto asked = 0;

    const Worker worker([&asked, &asked_again, due]() -> Worker::Next {
        ++asked;

        if (1 == asked) {
            return Worker::Due(due);
        }

        if (2 == asked) {
            asked_again.set_value(Worker::Clock::now());
        }

        return Worker::Due();
    });
    auto when = asked_again.get_future();

    ASSERT_EQ(when.wait_for(worker_timeout), future_status::ready);
    EXPECT_GE(when.get(), due);
}

TEST(WorkerTest, WithNothingDueAsksOnlyOnceWoken) {
    Queue queue;
    Worker worker([&queue] { return queue.next(); });

    ASSERT_TRUE(wait_until([&queue] { return queue.asked() >= 1; }));
    sleep_for(quiet_time);
    EXPECT_EQ(queue.asked(), 1);

    worker.wake();
    EXPECT_TRUE(wait_until([&queue] { return queue.asked() >= 2; }));
    sleep_for(quiet_time);
    EXPECT_EQ(queue.asked(), 2);
}

TEST(WorkerTest, WokenBeforeTheNextIsDue) {
    atomic<bool> ran{false};
    Queue queue(Worker::Clock::now() + far_off);
    Worker worker([&queue] { return queue.next(); });

    ASSERT_TRUE(wait_until([&queue] { return queue.asked() >= 1; }));
    queue.add([&ran] { ran = true; });
    worker.wake();

    EXPECT_TRUE(wait_until([&ran] { return ran.load(); }));
}

// What the owner is answering may already be out of date, so a wake that comes
// while it answers must not be lost.
TEST(WorkerTest, WokenWhileTheOwnerAnswers) {
    promise<void> answering;
    promise<void> release;
    const auto released = release.get_future().share();
    atomic<int> asked{0};
    Worker worker([&answering, &asked, released]() -> Worker::Next {
        if (1 == ++asked) {
            answering.set_value();
            released.wait();
        }

        return Worker::Due();
    });

    EXPECT_EQ(answering.get_future().wait_for(worker_timeout), future_status::ready);
    worker.wake();
    release.set_value();

    EXPECT_TRUE(wait_until([&asked] { return asked >= 2; }));
}

TEST(WorkerTest, GoesOnAfterWorkThatThrows) {
    const KeptLog log;
    atomic<bool> ran{false};
    Queue queue;

    queue.add([] { throw runtime_error("No luck"); });
    queue.add([&ran] { ran = true; });

    Worker worker([&queue] { return queue.next(); });

    EXPECT_TRUE(wait_until([&ran] { return ran.load(); }));
    worker.stop();

    const auto lines = log.lines();

    ASSERT_EQ(lines.size(), 1U);
    EXPECT_NE(lines.at(0).find("A backup worker could not finish its work: No luck"),
              string::npos)
        << lines.at(0);
}

TEST(WorkerTest, AfterAnOwnerThatThrowsAsksOnlyOnceWoken) {
    const KeptLog log;
    atomic<int> asked{0};
    Worker worker([&asked]() -> Worker::Next {
        if (1 == ++asked) {
            throw runtime_error("No idea");
        }

        return Worker::Due();
    });

    ASSERT_TRUE(wait_until([&log] { return !log.lines().empty(); }));
    sleep_for(quiet_time);
    EXPECT_EQ(asked, 1);
    worker.wake();
    EXPECT_TRUE(wait_until([&asked] { return asked >= 2; }));

    const auto lines = log.lines();

    ASSERT_EQ(lines.size(), 1U);
    EXPECT_NE(lines.at(0).find("A backup worker could not find its next work: No idea"),
              string::npos)
        << lines.at(0);
}

TEST(WorkerTest, StopWaitsForTheWorkUnderWayAndDoesNoMore) {
    promise<void> started;
    promise<void> release;
    const auto released = release.get_future().share();
    atomic<bool> finished{false};
    atomic<bool> ran_next{false};
    Queue queue;

    queue.add([&started, &finished, released] {
        started.set_value();
        released.wait();
        finished = true;
    });
    queue.add([&ran_next] { ran_next = true; });

    Worker worker([&queue] { return queue.next(); });

    EXPECT_EQ(started.get_future().wait_for(worker_timeout), future_status::ready);

    const auto stopping = async(launch::async, [&worker] { worker.stop(); });

    EXPECT_EQ(stopping.wait_for(quiet_time), future_status::timeout);
    release.set_value();
    ASSERT_EQ(stopping.wait_for(worker_timeout), future_status::ready);
    EXPECT_TRUE(finished);
    EXPECT_FALSE(ran_next);
}

TEST(WorkerTest, StopsWhileWaiting) {
    Queue queue(Worker::Clock::now() + far_off);
    Worker worker([&queue] { return queue.next(); });

    ASSERT_TRUE(wait_until([&queue] { return queue.asked() >= 1; }));

    const auto stopping = async(launch::async, [&worker] { worker.stop(); });

    EXPECT_EQ(stopping.wait_for(worker_timeout), future_status::ready);
}

TEST(WorkerTest, StoppedAsksForNoMore) {
    Queue queue;
    Worker worker([&queue] { return queue.next(); });

    ASSERT_TRUE(wait_until([&queue] { return queue.asked() >= 1; }));
    worker.stop();
    worker.wake();
    worker.stop();
    sleep_for(quiet_time);

    EXPECT_EQ(queue.asked(), 1);
}

TEST(WorkerTest, DestructorWaitsForTheWorkUnderWay) {
    promise<void> started;
    atomic<bool> finished{false};
    Queue queue;

    queue.add([&started, &finished] {
        started.set_value();
        sleep_for(quiet_time);
        finished = true;
    });

    auto worker = make_unique<Worker>([&queue] { return queue.next(); });

    EXPECT_EQ(started.get_future().wait_for(worker_timeout), future_status::ready);
    worker.reset();

    EXPECT_TRUE(finished);
}

TEST(WorkerTest, NeedsAnOwner) {
    EXPECT_THROW(const Worker worker(nullptr), invalid_argument);
}
