// libFuzzer calls this with inputs it makes up. ByteRange::try_parse() turns
// down a field it cannot read with an empty optional; anything else it does
// with an input, such as crash, hang, or throw, is a fault. The bytes of a
// range it reads, asked for by their first and last, must be read as the
// same range.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <string>

#include "http/ByteRange.hpp"

using http::ByteRange;
using std::abort;
using std::cerr;
using std::copy_n;
using std::numeric_limits;
using std::size_t;
using std::string;
using std::to_string;
using std::uint64_t;
using std::uint8_t;

namespace {

// Reads field for a file of file_size, and ends the program if what it reads
// is not read back the same.
void check(const string& field, uint64_t file_size) {
    const auto range = ByteRange::try_parse(field, file_size);

    if (!range || !range->is_satisfiable()) {
        return;
    }

    const auto last = range->start() + range->size() - 1;
    const auto text = "bytes=" + to_string(range->start()) + "-" + to_string(last);
    const auto reread = ByteRange::try_parse(text, file_size);

    if (!reread || reread->content_range() != range->content_range()) {
        cerr << "ByteRange did not read back what it read: " << text << '\n';
        abort();
    }
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    constexpr uint64_t some_size = 1000;
    string input(size, '\0');
    copy_n(data, size, input.begin());

    // The input is read as a field, and as the ranges of one in bytes.
    for (const auto& field : {input, "bytes=" + input}) {
        check(field, 0);
        check(field, some_size);
        check(field, numeric_limits<uint64_t>::max());
    }

    return 0;
}
