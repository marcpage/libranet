#include <gtest/gtest.h>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <mutex>
#include <stdexcept>
#include <vector>

#include "peer/Parallel.hpp"

using peer::sum_in_parallel;

namespace {

using Items = std::vector<std::size_t>;

// How long a call waits, at most, for the others to begin, so that a test
// fails rather than waits forever when they do not.
constexpr auto patience = std::chrono::seconds(10);

// Where calls wait for each other.
class Meeting {
public:
    // Whether as many as expected came, this one counted, before patience ran
    // out.
    bool join(std::size_t expected) {
        std::unique_lock lock(m_mutex);

        ++m_here;
        m_came.notify_all();
        return m_came.wait_for(lock, patience, [&] { return m_here >= expected; });
    }

private:
    std::mutex m_mutex;
    std::condition_variable m_came;
    std::size_t m_here{0}; // Guarded by m_mutex
};

// Whether ask, called with each of items at once, fails as a call does.
template<typename Ask>
bool fails(const Items& items, const Ask& ask) {
    try {
        (void)sum_in_parallel(items, ask);
    } catch (const std::runtime_error&) {
        return true;
    }

    return false;
}

// Fails for the first item, and otherwise counts itself in ended, once as many
// calls as expected have come to meeting.
std::size_t end_unless_first(std::size_t item, std::size_t expected, Meeting& meeting,
                             std::atomic<std::size_t>& ended) {
    (void)meeting.join(expected);

    if (1 == item) {
        throw std::runtime_error("The first fails");
    }

    ++ended;
    return item;
}

} // namespace

TEST(ParallelTest, WhatEachCallGivesIsAddedUp) {
    EXPECT_EQ(sum_in_parallel(Items{1, 2, 3}, [](std::size_t item) { return item * 2; }), 12U);
}

TEST(ParallelTest, CallsThatSayYesAreCounted) {
    EXPECT_EQ(sum_in_parallel(Items{1, 2, 3}, [](std::size_t item) { return item != 2; }), 2U);
}

TEST(ParallelTest, NoItemsAddUpToNothing) {
    EXPECT_EQ(sum_in_parallel(Items{}, [](std::size_t item) { return item; }), 0U);
}

// Each call ends only once all have begun.
TEST(ParallelTest, CallsAreMadeAtOnce) {
    const Items items{1, 2, 3};
    Meeting meeting;

    EXPECT_EQ(sum_in_parallel(items, [&](std::size_t) { return meeting.join(items.size()); }), 3U);
}

TEST(ParallelTest, WhatACallThrowsIsThrownOnceAllHaveEnded) {
    const Items items{1, 2, 3};
    Meeting meeting;
    std::atomic<std::size_t> ended{0};
    const auto call = [&](std::size_t item) {
        return end_unless_first(item, items.size(), meeting, ended);
    };

    EXPECT_TRUE(fails(items, call));
    EXPECT_EQ(ended, 2U);
}
