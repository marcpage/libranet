#include "Body.hpp"

#include <algorithm>
#include <cstddef>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "logger/Logger.hpp"
#include "storage/Zlib.hpp"
#include "types/Converter.hpp"
#include "types/Json.hpp"

using protocol::Body;
using std::clamp;
using std::invalid_argument;
using std::size_t;
using std::string;
using std::string_view;
using std::to_string;
using storage::Zlib;
using types::Converter;
using types::Json;

namespace {

// As the reference node does (HttpApi §6.1). A list may be compressed many
// times to find how much fits, and is hardly smaller at a slower level.
constexpr int compression_level = Zlib::balanced_level;

// How many times to estimate where the limit falls before halving the range
// instead, which takes no more than one attempt for each bit of its width.
constexpr size_t most_estimates = 8;

// A list's first count entries as they would be sent.
struct Attempt {
    size_t count = 0;
    Body body;
};

size_t size_of(const Attempt& attempt) noexcept {
    return attempt.body.text.size();
}

// The first count entries: their JSON, or where that is limit bytes or more,
// their JSON as a zlib stream, which may be too.
Attempt attempt_of(size_t count, const Body::JsonOfFirst& json_of_first, size_t limit) {
    auto json = json_of_first(count);

    if (json.size() < limit) {
        return {count, {std::move(json), false}};
    }

    const auto compressed = Zlib::compress(Converter::bytes_of(json), compression_level);

    return {count, {Converter::text_of(compressed), true}};
}

// Where the limit falls between as many as fit and as many as do not, if the
// size grows evenly from one to the other. It nearly does where the entries
// are alike, so this takes a few attempts where halving the range takes one
// for each bit of its width. It is kept apart from both, so that the range
// narrows.
size_t estimated_count(const Attempt& fitting, const Attempt& overflowing, size_t limit) {
    const auto counts = overflowing.count - fitting.count;
    const auto sizes = size_of(overflowing) - size_of(fitting);
    const auto room = limit - size_of(fitting);
    const auto count = fitting.count + (counts * room / sizes);

    return clamp(count, fitting.count + 1, overflowing.count - 1);
}

// As many entries as fit in less than limit bytes, between fitting, which
// does, and overflowing, which does not. The range between them is narrowed
// until they are one apart.
Attempt longest_between(Attempt fitting, Attempt overflowing,
                        const Body::JsonOfFirst& json_of_first, size_t limit) {
    for (size_t attempts = 0; overflowing.count - fitting.count > 1; ++attempts) {
        const auto count = attempts < most_estimates
                               ? estimated_count(fitting, overflowing, limit)
                               : fitting.count + ((overflowing.count - fitting.count) / 2);
        auto next = attempt_of(count, json_of_first, limit);

        if (size_of(next) < limit) {
            fitting = std::move(next);
        } else {
            overflowing = std::move(next);
        }
    }

    return fitting;
}

} // namespace

namespace protocol {

Json Body::read(string_view text, size_t decompressed_limit, string_view kind) {
    if (auto json = Json::try_parse(text)) {
        return std::move(*json);
    }

    // Not JSON as it is, so it can only be compressed.
    const auto content = Zlib::decompress(Converter::bytes_of(text), decompressed_limit);

    if (!content) {
        throw invalid_argument("A " + string(kind)
                               + " must be JSON, or one zlib stream of JSON of no more than "
                               + to_string(decompressed_limit) + " bytes");
    }

    return Json::parse(Converter::text_of(*content));
}

Body Body::write(string_view kind, size_t count, const JsonOfFirst& json_of_first,
                 size_t limit) {
    auto whole = attempt_of(count, json_of_first, limit);

    if (size_of(whole) < limit) {
        return std::move(whole.body);
    }

    auto none = attempt_of(0, json_of_first, limit);

    if (size_of(none) >= limit) {
        throw invalid_argument("A " + string(kind) + " cannot be sent in less than "
                               + to_string(limit) + " bytes");
    }

    auto longest = longest_between(std::move(none), std::move(whole), json_of_first, limit);

    lDebug << "Sending only the first" << longest.count << "of" << count << "entries of a" << kind
           << "as the rest do not fit in" << limit << "bytes";
    return std::move(longest.body);
}

} // namespace protocol
