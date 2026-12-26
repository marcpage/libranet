#pragma once

#include <algorithm>
#include <iterator>
#include <string>
#include <vector>

#include "storage/Identifier.hpp"

// What more than one of the stats tests uses: the ids of nodes, and the text
// of what a list holds.
namespace fixtures {

// The id of a node whose hash is digit, over and over.
inline storage::Identifier node(char digit) {
    return {"sha256", std::string(storage::Identifier::longest_hash_digits(), digit)};
}

// This node's own id.
inline storage::Identifier own_id() {
    return node('0');
}

// The text of each of entries, in order.
template<typename Entry>
std::vector<std::string> texts_of(const std::vector<Entry>& entries) {
    std::vector<std::string> texts;

    std::transform(entries.begin(), entries.end(), std::back_inserter(texts),
                   [](const Entry& entry) { return entry.to_string(); });
    return texts;
}

} // namespace fixtures
