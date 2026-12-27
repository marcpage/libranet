#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include "Identifier.hpp"

namespace storage {

// A prefix of a hash, in hex, as a search names one (HttpApi §6), kept in
// lower case. It is compared with a hash by its leading bits, not its digits.
class HashPrefix {
public:
    // In any case. Throws std::invalid_argument for text that is empty, is not
    // hex digits, or has more digits than the longest hash has.
    [[nodiscard]] static HashPrefix parse(std::string_view text);

    [[nodiscard]] std::size_t bits() const noexcept;
    // With identifier's hash, of whichever algorithm: no more than the shorter
    // of the two has.
    [[nodiscard]] std::size_t matching_bits(const Identifier& identifier) const;
    // No more than the shorter of the two has.
    [[nodiscard]] std::size_t matching_bits(const HashPrefix& other) const;
    // Whether left matches this better than right does: it shares more leading
    // bits with it, or as many and comes first in order of algorithm and hash.
    [[nodiscard]] bool prefers(const Identifier& left, const Identifier& right) const;
    // The prefixes that each hash sharing its leading bits with this, as many
    // as shared_bits, begins with one of: as many of its digits as those bits
    // fill, or, when they fill none, each digit that shares them.
    [[nodiscard]] std::vector<HashPrefix> covering(std::size_t shared_bits) const;
    [[nodiscard]] const std::string& to_string() const noexcept;

    // By digits, so that a prefix is not equal to a longer one it begins.
    friend bool operator==(const HashPrefix& left, const HashPrefix& right) noexcept;
    friend bool operator!=(const HashPrefix& left, const HashPrefix& right) noexcept;
    friend bool operator<(const HashPrefix& left, const HashPrefix& right) noexcept;

private:
    static constexpr unsigned int top_bit = 0x8U;

    std::string m_hex;

    explicit HashPrefix(std::string hex);

    [[nodiscard]] std::size_t _matching_bits(std::string_view hash) const;
    [[nodiscard]] static unsigned int _value(char digit);
    [[nodiscard]] static std::size_t _leading_clear_bits(unsigned int digit);
};

} // namespace storage
