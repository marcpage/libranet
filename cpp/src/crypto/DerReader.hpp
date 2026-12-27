#pragma once

#include <cstddef>
#include <vector>

namespace crypto {

// Reads DER, ITU-T X.690's encoding that has one way to write each value.
class DerReader {
public:
    using Data = std::vector<std::byte>;

    // Where an element is in the bytes it was read from: from its tag, at
    // begin, to end, with its contents from start.
    struct Element {
        std::size_t begin;
        std::size_t start;
        std::size_t end;
    };

    static constexpr std::byte integer_tag{0x02};
    static constexpr std::byte bit_string_tag{0x03};
    static constexpr std::byte octet_string_tag{0x04};
    static constexpr std::byte object_identifier_tag{0x06};
    static constexpr std::byte sequence_tag{0x30};

    // A length under 0x80 is its one byte. Otherwise, that byte is 0x80 plus
    // how many bytes follow it, big-endian, with none to spare.
    static constexpr unsigned int long_length = 0x80U;

    // The element at offset, which must have tag and end by limit, and moves
    // offset past it. Throws std::invalid_argument if there is none.
    [[nodiscard]] static Element read(const Data& der, std::size_t& offset, std::size_t limit,
                                      std::byte tag);

    DerReader() = delete;
    ~DerReader() = delete;
    DerReader(const DerReader&) = delete;
    DerReader& operator=(const DerReader&) = delete;
    DerReader(DerReader&&) = delete;
    DerReader& operator=(DerReader&&) = delete;

private:
    // A key's lengths take no more.
    static constexpr std::size_t most_length_bytes = 4;

    [[nodiscard]] static std::size_t _read_length(const Data& der, std::size_t& offset,
                                                  std::size_t limit);
};

} // namespace crypto
