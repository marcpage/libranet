#pragma once

#include <algorithm>
#include <cstddef>
#include <future>
#include <iterator>
#include <vector>

namespace peer {

class Parallel {
public:
    // Calls ask with each of items at once, each on a thread of its own, and
    // gives the sum of what the calls give, where true counts as one. Throws
    // what a call throws, and what std::async() throws, once every call begun
    // has ended.
    template<typename Items, typename Ask>
    [[nodiscard]] static std::size_t sum(const Items& items, const Ask& ask);

    Parallel() = delete;
    ~Parallel() = delete;
    Parallel(const Parallel&) = delete;
    Parallel& operator=(const Parallel&) = delete;
    Parallel(Parallel&&) = delete;
    Parallel& operator=(Parallel&&) = delete;
};

template<typename Items, typename Ask>
std::size_t Parallel::sum(const Items& items, const Ask& ask) {
    // Each waits for its call as it goes, so no call outlives items or ask.
    std::vector<std::future<std::size_t>> answers;
    std::size_t total = 0;

    answers.reserve(items.size());
    std::transform(items.begin(), items.end(), std::back_inserter(answers),
                   [&ask](const auto& item) {
        return std::async(std::launch::async,
                          [&ask, &item] { return static_cast<std::size_t>(ask(item)); });
    });

    for (auto& answer : answers) {
        total += answer.get();
    }

    return total;
}

} // namespace peer
