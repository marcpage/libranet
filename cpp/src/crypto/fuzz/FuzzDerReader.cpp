// libFuzzer calls this with inputs it makes up. DerReader turns down an input
// that does not hold the element it is asked for with std::invalid_argument;
// anything else it does with an input, such as crash, hang, or throw something
// else, is a fault. An element it reads must be within the input, with the one
// header DER has for contents of its size.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <iterator>
#include <stdexcept>

#include "crypto/DerReader.hpp"
#include "types/Constants.hpp"

using crypto::DerReader;

namespace {

// How many bytes the tag and the length of an element take, with size bytes of
// contents.
std::size_t header_size(std::size_t size) {
    constexpr std::size_t longest_short_length = 0x7F;
    std::size_t header = 2;

    if (size > longest_short_length) {
        for (; size > 0; size >>= types::bits_per_byte) {
            ++header;
        }
    }

    return header;
}

// Stops the program if element, read at offset, is not all within the input,
// in the form DER has for it.
void check(const DerReader::Element& element, std::size_t offset, std::size_t size) {
    if (element.begin != offset || element.start < element.begin || element.end < element.start
        || element.end > size) {
        std::cerr << "An element that is not within the input\n";
        std::abort();
    }

    if (element.start - element.begin != header_size(element.end - element.start)) {
        std::cerr << "An element whose length is not in its shortest form\n";
        std::abort();
    }
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    DerReader::Data input(size);
    std::transform(data, std::next(data, static_cast<std::ptrdiff_t>(size)), input.begin(),
                   [](std::uint8_t byte) { return static_cast<std::byte>(byte); });

    std::size_t offset = 0;

    // Each element after the one before it, whatever its tag.
    while (offset < size) {
        const auto begin = offset;

        try {
            check(DerReader::read(input, offset, size, input.at(begin)), begin, size);
        } catch (const std::invalid_argument&) {
            return 0;
        }

        if (offset <= begin) {
            std::cerr << "An element read without moving past it\n";
            std::abort();
        }
    }

    return 0;
}
