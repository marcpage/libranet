#pragma once

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "Identifier.hpp"
#include "types/Constants.hpp"
#include "types/Converter.hpp"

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

inline HashPrefix HashPrefix::parse(std::string_view text) {
    return HashPrefix(std::string(text));
}

inline std::size_t HashPrefix::bits() const noexcept {
    return m_hex.size() * types::bits_per_hex_digit;
}

inline std::size_t HashPrefix::matching_bits(const Identifier& identifier) const {
    return _matching_bits(identifier.hash());
}

inline std::size_t HashPrefix::matching_bits(const HashPrefix& other) const {
    return _matching_bits(other.m_hex);
}

inline bool HashPrefix::prefers(const Identifier& left, const Identifier& right) const {
    const auto left_bits = matching_bits(left);
    const auto right_bits = matching_bits(right);

    if (left_bits != right_bits) {
        return left_bits > right_bits;
    }

    return left < right;
}

inline std::vector<HashPrefix> HashPrefix::covering(std::size_t shared_bits) const {
    const auto digits = shared_bits / types::bits_per_hex_digit;
    std::vector<HashPrefix> prefixes;

    if (digits > 0) {
        prefixes.push_back(parse(m_hex.substr(0, digits)));
        return prefixes;
    }

    for (const auto digit : types::hex_digits) {
        auto first = parse(std::string(1, digit));

        if (first.matching_bits(*this) >= shared_bits) {
            prefixes.push_back(std::move(first));
        }
    }

    return prefixes;
}

inline const std::string& HashPrefix::to_string() const noexcept {
    return m_hex;
}

inline bool operator==(const HashPrefix& left, const HashPrefix& right) noexcept {
    return left.m_hex == right.m_hex;
}

inline bool operator!=(const HashPrefix& left, const HashPrefix& right) noexcept {
    return !(left == right);
}

inline bool operator<(const HashPrefix& left, const HashPrefix& right) noexcept {
    return left.m_hex < right.m_hex;
}

inline HashPrefix::HashPrefix(std::string hex)
    : m_hex(std::move(hex)) {
    if (m_hex.empty() || m_hex.size() > Identifier::longest_hash_digits()
        || m_hex.find_first_not_of(types::hex_digits_either_case) != std::string::npos) {
        throw std::invalid_argument("Invalid hash prefix: not 1 to "
                                    + std::to_string(Identifier::longest_hash_digits())
                                    + " hex digits");
    }

    m_hex = types::Converter::lower_case(m_hex);
}

// How many leading bits this shares with a hash in lower-case hex: four for
// each digit before the first that differs, then as many as the two digits
// there share at the top.
inline std::size_t HashPrefix::_matching_bits(std::string_view hash) const {
    const std::string_view prefix(m_hex);
    const auto differing = std::mismatch(prefix.begin(), prefix.end(), hash.begin(), hash.end());
    const auto digits = static_cast<std::size_t>(std::distance(prefix.begin(), differing.first));
    const auto shared_bits = digits * types::bits_per_hex_digit;

    if (differing.first == prefix.end() || differing.second == hash.end()) {
        return shared_bits;
    }

    return shared_bits + _leading_clear_bits(_value(*differing.first) ^ _value(*differing.second));
}

// The value of a lower-case hex digit.
inline unsigned int HashPrefix::_value(char digit) {
    return static_cast<unsigned int>(types::hex_digits.find(digit));
}

// How many of a digit's four bits are clear, from the top, before the first
// that is set.
inline std::size_t HashPrefix::_leading_clear_bits(unsigned int digit) {
    std::size_t clear_bits = 0;

    for (unsigned int mask = top_bit;
         clear_bits < types::bits_per_hex_digit && 0U == (digit & mask); mask >>= 1U) {
        ++clear_bits;
    }

    return clear_bits;
}

} // namespace storage
