#pragma once

#include <algorithm>
#include <cstddef>
#include <future>
#include <iterator>
#include <vector>

namespace peer {

// Calls ask with each of items at once, each on a thread of its own, and gives
// the sum of what the calls give, where true counts as one. Throws what a call
// throws, and what std::async() throws, once every call begun has ended.
template<typename Items, typename Ask>
[[nodiscard]] std::size_t sum_in_parallel(const Items& items, const Ask& ask) {
    // Each waits for its call as it goes, so no call outlives items or ask.
    std::vector<std::future<std::size_t>> answers;
    std::size_t sum = 0;

    answers.reserve(items.size());
    std::transform(items.begin(), items.end(), std::back_inserter(answers),
                   [&ask](const auto& item) {
        return std::async(std::launch::async,
                          [&ask, &item] { return static_cast<std::size_t>(ask(item)); });
    });

    for (auto& answer : answers) {
        sum += answer.get();
    }

    return sum;
}

} // namespace peer
