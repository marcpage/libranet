#pragma once

#include <cstddef>
#include <optional>
#include <stdexcept>

#include "IReader.hpp"

namespace io {

class LimitExceeded : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

// Reads from another reader no more than a limit. A read asking for more than
// remains throws LimitExceeded before reading anything, so one goes over a
// BufferedReader rather than under it.
class MeteredReader final : public IReader {
public:
    MeteredReader(IReader::Ptr upstream, std::size_t max_bytes);

    void reset(std::size_t max_bytes) noexcept;
    [[nodiscard]] std::size_t bytes_read() const noexcept;
    [[nodiscard]] std::size_t remaining() const noexcept;

    [[nodiscard]] std::optional<std::size_t> read_some(std::byte* data, std::size_t size) override;

private:
    IReader::Ptr m_upstream;
    std::size_t m_max_bytes;
    std::size_t m_bytes_read{0};
};

} // namespace io
