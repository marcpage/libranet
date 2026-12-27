#include "MeteredReader.hpp"

#include <cstddef>
#include <optional>
#include <utility>

#include "IReader.hpp"
#include "types/Check.hpp"

using std::byte;
using std::optional;
using std::size_t;
using types::Check;

namespace io {

MeteredReader::MeteredReader(IReader::Ptr upstream, size_t max_bytes)
    : m_upstream(Check::present(std::move(upstream), "A MeteredReader's upstream reader"))
    , m_max_bytes(max_bytes) {}

void MeteredReader::reset(size_t max_bytes) noexcept {
    m_max_bytes = max_bytes;
    m_bytes_read = 0;
}

size_t MeteredReader::bytes_read() const noexcept {
    return m_bytes_read;
}

size_t MeteredReader::remaining() const noexcept {
    if (m_bytes_read >= m_max_bytes) {
        return 0;
    }

    return m_max_bytes - m_bytes_read;
}

optional<size_t> MeteredReader::read_some(byte* data, size_t size) {
    if (0 == size) {
        return size_t{0};
    }

    if (size > remaining()) {
        throw LimitExceeded("Read exceeds configured byte limit");
    }

    const auto read = m_upstream->read_some(data, size);

    if (read) {
        m_bytes_read += *read;
    }

    return read;
}

} // namespace io
