#include "IReader.hpp"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <string>
#include <vector>

#include "types/Constants.hpp"

using std::byte;
using std::min;
using std::nullopt;
using std::optional;
using std::ptrdiff_t;
using std::size_t;
using std::string;
using std::vector;
using types::read_chunk_size;

namespace io {

optional<string> IReader::read_line(EolAction eol_action) {
    string raw = read_until('\n');

    if (!raw.empty() && '\n' == raw.back()) {
        raw.pop_back();
    } else if (EolAction::MustHaveEol == eol_action) {
        return nullopt;
    }

    if (!raw.empty() && '\r' == raw.back()) {
        raw.pop_back();
    }

    return raw;
}

// Reads a piece at a time, so that a size larger than the input takes no
// more memory than the input has.
vector<byte> IReader::read_exact(size_t size) {
    vector<byte> result;
    vector<byte> piece;

    while (result.size() < size) {
        piece.resize(min(read_chunk_size, size - result.size()));

        const auto read = read_some(piece.data(), piece.size());

        if (!read || 0 == *read) {
            break;
        }

        result.insert(result.end(), piece.begin(),
                      piece.begin() + static_cast<ptrdiff_t>(*read));
    }

    return result;
}

string IReader::read_until(char delimiter) {
    string result;
    const auto target = static_cast<byte>(delimiter);

    while (true) {
        byte single_byte{};
        const auto read = read_some(&single_byte, 1);

        if (!read || 0 == *read) {
            break;
        }

        result.push_back(static_cast<char>(single_byte));

        if (single_byte == target) {
            break;
        }
    }

    return result;
}

} // namespace io
