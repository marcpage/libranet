// libFuzzer calls this with inputs it makes up. SearchResults::from_body()
// turns down a body that is not a search answer, as JSON or as zlib-compressed
// JSON, with std::invalid_argument; anything else it does with an input, such
// as crash, hang, or throw something else, is a fault. What it reads, it must
// write as a body that it reads back as the same results, and writes again the
// same. Only an answer too large to send names fewer of them.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>

#include "protocol/SearchResults.hpp"
#include "types/Constants.hpp"

using protocol::SearchResults;
using std::abort;
using std::cerr;
using std::copy_n;
using std::equal;
using std::invalid_argument;
using std::nullopt;
using std::optional;
using std::size_t;
using std::string;
using std::uint8_t;
using types::Megabyte;

namespace {

// Far more than what the fuzzer's inputs, of a few KiB, hold, but little
// enough that a body that expands far does not take its memory.
constexpr size_t decompressed_limit = 1 * Megabyte;

// The answer body is, or nothing when from_body() turns it down.
optional<SearchResults> parsed(const string& body) {
    try {
        return SearchResults::from_body(body, decompressed_limit);
    } catch (const invalid_argument&) {
        return nullopt;
    }
}

// Whether reread names read's results, or, when its body is compressed, as
// many of the first of them as fit.
bool names_results_of(const SearchResults& reread, const SearchResults& read,
                      bool compressed) {
    const auto& named = reread.results();
    const auto& found = read.results();

    if (named.size() > found.size() || (!compressed && named.size() != found.size())) {
        return false;
    }

    return equal(named.begin(), named.end(), found.begin());
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    string input(size, '\0');
    copy_n(data, size, input.begin());
    const auto read = parsed(input);

    if (!read) {
        return 0;
    }

    const auto body = read->body();
    const auto reread = SearchResults::from_body(body.text, decompressed_limit);

    if (!names_results_of(reread, *read, body.compressed) || reread.body().text != body.text) {
        cerr << "SearchResults did not read back what it wrote: " << body.text << '\n';
        abort();
    }

    return 0;
}
