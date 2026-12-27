#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

#include "IReader.hpp"

namespace io {

// Reads from another reader a buffer at a time, keeping what it reads ahead
// for its next read.
class BufferedReader final : public IReader {
public:
    // Most requests' line and headers come in one read.
    static constexpr std::size_t default_buffer_size = 4'096;

    explicit BufferedReader(IReader::Ptr upstream,
                            std::size_t buffer_size = default_buffer_size);

    [[nodiscard]] std::string read_until(char delimiter) override;
    [[nodiscard]] std::size_t buffered_bytes() const noexcept;

    [[nodiscard]] std::optional<std::size_t> read_some(std::byte* data, std::size_t size) override;

private:
    IReader::Ptr m_upstream;
    std::vector<std::byte> m_buffer;
    std::size_t m_position{0};
    std::size_t m_end{0};

    [[nodiscard]] bool _refill();
};

} // namespace io
