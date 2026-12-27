#include "DerReader.hpp"

#include <cstddef>
#include <stdexcept>

#include "types/Constants.hpp"

using crypto::DerReader;
using std::byte;
using std::invalid_argument;
using std::size_t;
using std::to_integer;
using types::bits_per_byte;

namespace {

// A key's lengths take no more.
constexpr size_t most_length_bytes = 4;

// The length at offset, which must end by limit, and moves offset past it.
size_t read_length(const DerReader::Data& der, size_t& offset, size_t limit) {
    if (offset >= limit) {
        throw invalid_argument("The DER element is cut short");
    }

    const auto first = to_integer<size_t>(der.at(offset));

    ++offset;

    if (first < DerReader::long_length) {
        return first;
    }

    const auto length_bytes = first - DerReader::long_length;

    // 0x80 alone is BER's indefinite length, which DER has not. The length
    // must need every byte given, and the long form at all.
    if (0 == length_bytes || length_bytes > most_length_bytes || limit - offset < length_bytes
        || der.at(offset) == byte{0x00}) {
        throw invalid_argument("Not a DER length");
    }

    size_t length = 0;

    for (size_t index = 0; index < length_bytes; ++index) {
        length = (length << bits_per_byte)
                 | to_integer<size_t>(der.at(offset + index));
    }

    offset += length_bytes;

    if (length < DerReader::long_length) {
        throw invalid_argument("Not a DER length");
    }

    return length;
}

} // namespace

namespace crypto {

DerReader::Element DerReader::read(const Data& der, size_t& offset,
                                   size_t limit, byte tag) {
    if (limit > der.size() || offset >= limit || der.at(offset) != tag) {
        throw invalid_argument("Not the DER element expected");
    }

    auto start = offset + 1;
    const auto size = read_length(der, start, limit);

    if (limit - start < size) {
        throw invalid_argument("The DER element is cut short");
    }

    const Element element{offset, start, start + size};

    offset = element.end;
    return element;
}

} // namespace crypto
