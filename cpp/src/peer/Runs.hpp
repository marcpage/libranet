#pragma once

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <vector>

#include "types/Check.hpp"

namespace peer {

class Runs {
public:
    // items, in their order, in runs of run_length, but the last, which holds
    // what is left. Throws std::invalid_argument for a run length of zero.
    template<typename Item>
    [[nodiscard]] static std::vector<std::vector<Item>> of(const std::vector<Item>& items,
                                                           std::size_t run_length);

    Runs() = delete;
    ~Runs() = delete;
    Runs(const Runs&) = delete;
    Runs& operator=(const Runs&) = delete;
    Runs(Runs&&) = delete;
    Runs& operator=(Runs&&) = delete;
};

template<typename Item>
std::vector<std::vector<Item>> Runs::of(const std::vector<Item>& items, std::size_t run_length) {
    std::vector<std::vector<Item>> runs;

    (void)types::Check::positive(run_length, "The most items in a run");

    for (std::size_t start = 0; start < items.size(); start += run_length) {
        const auto first = std::next(items.begin(), static_cast<std::ptrdiff_t>(start));
        const auto count = std::min(run_length, items.size() - start);

        runs.emplace_back(first, std::next(first, static_cast<std::ptrdiff_t>(count)));
    }

    return runs;
}

} // namespace peer
