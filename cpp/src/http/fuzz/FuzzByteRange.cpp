// libFuzzer calls this with inputs it makes up. ByteRange::parse() turns down
// a field it cannot read with an empty optional; anything else it does with
// an input, such as crash, hang, or throw, is a fault. The bytes of a range
// it reads, asked for by their first and last, must be read as the same
// range.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <string>

#include "http/ByteRange.hpp"

using http::ByteRange;

namespace {

// Reads field for a file of file_size, and ends the program if what it reads
// is not read back the same.
void check(const std::string& field, std::uint64_t file_size) {
    const auto range = ByteRange::parse(field, file_size);

    if (!range || !range->is_satisfiable()) {
        return;
    }

    const auto last = range->start() + range->size() - 1;
    const auto text = "bytes=" + std::to_string(range->start()) + "-" + std::to_string(last);
    const auto reread = ByteRange::parse(text, file_size);

    if (!reread || reread->content_range() != range->content_range()) {
        std::cerr << "ByteRange did not read back what it read: " << text << '\n';
        std::abort();
    }
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    constexpr std::uint64_t some_size = 1000;
    std::string input(size, '\0');
    std::copy_n(data, size, input.begin());

    // The input is read as a field, and as the ranges of one in bytes.
    for (const auto& field : {input, "bytes=" + input}) {
        check(field, 0);
        check(field, some_size);
        check(field, std::numeric_limits<std::uint64_t>::max());
    }

    return 0;
}
