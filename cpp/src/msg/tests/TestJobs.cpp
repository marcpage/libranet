#include <gtest/gtest.h>
#include <atomic>
#include <chrono>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "msg/Jobs.hpp"

using msg::Jobs;
using namespace std::chrono_literals;

namespace {

// How long a test waits for a job to get somewhere. A wait ends as soon as it
// does, so only a failing test waits this long; it is generous because a
// sanitizer build, sharing a slow machine with other tests, can take far
// longer than a test run alone.
constexpr auto job_timeout = 5s;

// How long a test watches for what should not happen.
constexpr auto quiet_time = 20ms;

template<typename Predicate>
bool wait_until(Predicate predicate) {
    const auto deadline = std::chrono::steady_clock::now() + job_timeout;

    while (std::chrono::steady_clock::now() < deadline) {
        if (predicate()) {
            return true;
        }

        std::this_thread::sleep_for(1ms);
    }

    return predicate();
}

// Keeps the lines jobs log, from whichever thread logs them.
class Lines {
public:
    [[nodiscard]] Jobs::Logger logger() {
        return [this](const std::string& line) {
            const std::scoped_lock lock(m_mutex);
            m_lines.push_back(line);
        };
    }

    [[nodiscard]] std::vector<std::string> all() const {
        const std::scoped_lock lock(m_mutex);
        return m_lines;
    }

private:
    mutable std::mutex m_mutex;
    std::vector<std::string> m_lines; // Guarded by m_mutex
};

} // namespace

TEST(JobsTest, RunsJobsAtOnce) {
    std::promise<void> first_ran;
    std::promise<void> second_ran;
    const auto first = first_ran.get_future().share();
    const auto second = second_ran.get_future().share();
    std::atomic<int> met{0};
    Jobs jobs;

    // Each waits for the other, so neither meets it unless both run at once.
    jobs.start([&first_ran, &met, second] {
        first_ran.set_value();
        met += std::future_status::ready == second.wait_for(job_timeout) ? 1 : 0;
    });
    jobs.start([&second_ran, &met, first] {
        second_ran.set_value();
        met += std::future_status::ready == first.wait_for(job_timeout) ? 1 : 0;
    });
    jobs.stop();

    EXPECT_EQ(met, 2);
}

TEST(JobsTest, StopWaitsForJobsRunning) {
    std::promise<void> release;
    const auto released = release.get_future().share();
    std::atomic<int> finished{0};
    Jobs jobs;

    for (auto job = 0; job < 3; ++job) {
        jobs.start([released, &finished] {
            released.wait();
            ++finished;
        });
    }

    const auto stopping = std::async(std::launch::async, [&jobs] { jobs.stop(); });

    EXPECT_EQ(stopping.wait_for(quiet_time), std::future_status::timeout);
    release.set_value();
    ASSERT_EQ(stopping.wait_for(job_timeout), std::future_status::ready);
    EXPECT_EQ(finished, 3);
}

TEST(JobsTest, AJobRunningStartsNoneOnceStopping) {
    std::atomic<int> runs{0};
    std::function<void()> run_again;
    Jobs jobs;

    // Each job starts the next, so there is one running whenever it stops.
    run_again = [&jobs, &runs, &run_again] {
        ++runs;
        jobs.start(run_again);
    };
    jobs.start(run_again);
    ASSERT_TRUE(wait_until([&runs] { return runs >= 3; }));
    jobs.stop();

    const auto runs_when_stopped = runs.load();

    std::this_thread::sleep_for(quiet_time);
    EXPECT_EQ(runs, runs_when_stopped);
}

TEST(JobsTest, StartsNoneOnceStopped) {
    std::atomic<bool> ran{false};
    Jobs jobs;

    jobs.stop();
    jobs.start([&ran] { ran = true; });

    std::this_thread::sleep_for(quiet_time);
    EXPECT_FALSE(ran);
}

TEST(JobsTest, DestructorWaitsForJobsRunning) {
    std::atomic<bool> finished{false};

    {
        Jobs jobs;

        jobs.start([&finished] {
            std::this_thread::sleep_for(quiet_time);
            finished = true;
        });
    }

    EXPECT_TRUE(finished);
}

TEST(JobsTest, StopTwiceThenDestroy) {
    std::atomic<bool> ran{false};
    Jobs jobs;

    jobs.start([&ran] { ran = true; });
    jobs.stop();
    jobs.stop();
    EXPECT_TRUE(ran);
}

TEST(JobsTest, LogsAJobThatThrows) {
    Lines lines;
    std::atomic<bool> ran{false};
    Jobs jobs(lines.logger());

    jobs.start([] { throw std::runtime_error("No luck"); });
    jobs.start([&ran] { ran = true; });
    jobs.stop();

    EXPECT_EQ(lines.all(), std::vector<std::string>{"A job could not finish: No luck"});
    EXPECT_TRUE(ran);
}

TEST(JobsTest, AJobMayThrowWithNoLogger) {
    std::atomic<bool> ran{false};
    Jobs jobs;

    jobs.start([] { throw std::runtime_error("No luck"); });
    jobs.start([&ran] { ran = true; });
    jobs.stop();

    EXPECT_TRUE(ran);
}

TEST(JobsTest, LetsGoOfFinishedJobsAsOthersStart) {
    auto held = std::make_shared<int>(0);
    const std::weak_ptr<int> held_by_job = held;
    Jobs jobs;

    jobs.start([held] { ++*held; });
    held.reset();

    EXPECT_TRUE(wait_until([&jobs, &held_by_job] {
        jobs.start([] {});
        return held_by_job.expired();
    }));
}
