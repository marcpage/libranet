#pragma once

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <vector>

#include "types/Check.hpp"

namespace peer {

class Batches {
public:
    // items, in their order, in batches of batch_size, but the last, which holds
    // what is left. Throws std::invalid_argument for a batch size of zero.
    template<typename Item>
    [[nodiscard]] static std::vector<std::vector<Item>> of(const std::vector<Item>& items,
                                                           std::size_t batch_size);

    Batches() = delete;
    ~Batches() = delete;
    Batches(const Batches&) = delete;
    Batches& operator=(const Batches&) = delete;
    Batches(Batches&&) = delete;
    Batches& operator=(Batches&&) = delete;
};

template<typename Item>
std::vector<std::vector<Item>> Batches::of(const std::vector<Item>& items, std::size_t batch_size) {
    std::vector<std::vector<Item>> batches;

    (void)types::Check::positive(batch_size, "The most items in a batch");

    for (std::size_t start = 0; start < items.size(); start += batch_size) {
        const auto first = std::next(items.begin(), static_cast<std::ptrdiff_t>(start));
        const auto count = std::min(batch_size, items.size() - start);

        batches.emplace_back(first, std::next(first, static_cast<std::ptrdiff_t>(count)));
    }

    return batches;
}

} // namespace peer
