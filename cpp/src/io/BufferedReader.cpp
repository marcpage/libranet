#include "BufferedReader.hpp"

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "IReader.hpp"
#include "types/Check.hpp"

using std::back_inserter;
using std::copy_n;
using std::distance;
using std::find;
using std::min;
using std::next;
using std::nullopt;
using std::optional;
using std::ptrdiff_t;
using std::size_t;
using std::string;
using std::to_integer;
using std::transform;
using types::Check;

namespace io {

BufferedReader::BufferedReader(IReader::Ptr upstream, size_t buffer_size)
    : m_upstream(Check::present(std::move(upstream), "A BufferedReader's upstream reader"))
    , m_buffer(Check::positive(buffer_size, "A BufferedReader's buffer size")) {}

size_t BufferedReader::buffered_bytes() const noexcept {
    return m_end - m_position;
}

// Fills the buffer, in place of what it held, with what the upstream reader
// has. Returns false at the end of its input.
bool BufferedReader::_refill() {
    m_position = 0;
    m_end = 0;

    const auto read = m_upstream->read_some(m_buffer.data(), m_buffer.size());

    if (!read || 0 == *read) {
        return false;
    }

    m_end = *read;
    return true;
}

optional<size_t> BufferedReader::read_some(std::byte* data, size_t size) {
    if (0 == size) {
        return size_t{0};
    }

    if (m_position >= m_end) {
        // A read as large as the buffer gains nothing from it.
        if (size >= m_buffer.size()) {
            return m_upstream->read_some(data, size);
        }

        if (!_refill()) {
            return nullopt;
        }
    }

    const size_t to_copy = min(size, buffered_bytes());
    const auto first = m_buffer.begin() + static_cast<ptrdiff_t>(m_position);

    copy_n(first, to_copy, data);
    m_position += to_copy;
    return to_copy;
}

string BufferedReader::read_until(char delimiter) {
    string result;
    const auto target = static_cast<std::byte>(delimiter);

    while (m_position < m_end || _refill()) {
        const auto start = m_buffer.begin() + static_cast<ptrdiff_t>(m_position);
        const auto end = m_buffer.begin() + static_cast<ptrdiff_t>(m_end);
        const auto found = find(start, end, target);
        const auto taken = found == end ? end : next(found);

        transform(start, taken, back_inserter(result), [](std::byte byte) {
            return static_cast<char>(to_integer<unsigned char>(byte));
        });
        m_position += static_cast<size_t>(distance(start, taken));

        if (found != end) {
            break;
        }
    }

    return result;
}

} // namespace io
