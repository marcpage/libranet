#pragma once

#include <algorithm>
#include <cstddef>
#include <functional>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

#include "types/Constants.hpp"
#include "types/Json.hpp"

namespace protocol {

// A list as it is sent (HttpApi §6.1, §10.6, §10.7.1). kind names it in
// what is thrown and logged, such as "node list".
struct Body {
    // The JSON of a list's first count entries.
    using JsonOfFirst = std::function<std::string(std::size_t count)>;

    // As it is sent, compressed or not.
    static constexpr std::size_t max_size = types::max_block_size;

    std::string text;
    // As one zlib stream. A search's answer then says so with
    // Content-Encoding: deflate (HttpApi §6.1), and a node or seek list does
    // not (§10.6).
    bool compressed = false;

    // JSON, or one zlib stream of no more than decompressed_limit bytes of
    // JSON. Throws std::invalid_argument for text that is neither.
    [[nodiscard]] static types::Json read(std::string_view text, std::size_t decompressed_limit,
                                          std::string_view kind);

    // Less than limit bytes: compressed only when too large, and leaving out
    // the entries at its end that do not fit even then. Throws
    // std::invalid_argument for a limit too small for an empty list.
    [[nodiscard]] static Body write(std::string_view kind, std::size_t count,
                                    const JsonOfFirst& json_of_first,
                                    std::size_t limit = max_size);

    // The text of each of the first count of entries, or of all of them when
    // there are fewer.
    template<typename Entry>
    [[nodiscard]] static types::Json::Array texts_of(const std::vector<Entry>& entries,
                                                     std::size_t count);
};

template<typename Entry>
types::Json::Array Body::texts_of(const std::vector<Entry>& entries, std::size_t count) {
    const auto kept = std::min(count, entries.size());
    types::Json::Array texts;

    texts.reserve(kept);
    std::transform(entries.begin(), std::next(entries.begin(), static_cast<std::ptrdiff_t>(kept)),
                   std::back_inserter(texts),
                   [](const Entry& entry) { return types::Json(entry.to_string()); });
    return texts;
}

} // namespace protocol
