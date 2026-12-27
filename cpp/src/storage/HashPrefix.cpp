#include "HashPrefix.hpp"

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

using std::distance;
using std::invalid_argument;
using std::mismatch;
using std::size_t;
using std::string;
using std::string_view;
using std::vector;
using types::bits_per_hex_digit;
using types::Converter;
using types::hex_digits;
using types::hex_digits_either_case;

namespace storage {

HashPrefix HashPrefix::parse(string_view text) {
    return HashPrefix(string(text));
}

size_t HashPrefix::bits() const noexcept {
    return m_hex.size() * bits_per_hex_digit;
}

size_t HashPrefix::matching_bits(const Identifier& identifier) const {
    return _matching_bits(identifier.hash());
}

size_t HashPrefix::matching_bits(const HashPrefix& other) const {
    return _matching_bits(other.m_hex);
}

bool HashPrefix::prefers(const Identifier& left, const Identifier& right) const {
    const auto left_bits = matching_bits(left);
    const auto right_bits = matching_bits(right);

    if (left_bits != right_bits) {
        return left_bits > right_bits;
    }

    return left < right;
}

vector<HashPrefix> HashPrefix::covering(size_t shared_bits) const {
    const auto digits = shared_bits / bits_per_hex_digit;
    vector<HashPrefix> prefixes;

    if (digits > 0) {
        prefixes.push_back(parse(m_hex.substr(0, digits)));
        return prefixes;
    }

    for (const auto digit : hex_digits) {
        auto first = parse(string(1, digit));

        if (first.matching_bits(*this) >= shared_bits) {
            prefixes.push_back(std::move(first));
        }
    }

    return prefixes;
}

const string& HashPrefix::to_string() const noexcept {
    return m_hex;
}

bool operator==(const HashPrefix& left, const HashPrefix& right) noexcept {
    return left.m_hex == right.m_hex;
}

bool operator!=(const HashPrefix& left, const HashPrefix& right) noexcept {
    return !(left == right);
}

bool operator<(const HashPrefix& left, const HashPrefix& right) noexcept {
    return left.m_hex < right.m_hex;
}

HashPrefix::HashPrefix(string hex)
    : m_hex(std::move(hex)) {
    if (m_hex.empty() || m_hex.size() > Identifier::longest_hash_digits()
        || m_hex.find_first_not_of(hex_digits_either_case) != string::npos) {
        throw invalid_argument("Invalid hash prefix: not 1 to "
                               + std::to_string(Identifier::longest_hash_digits())
                               + " hex digits");
    }

    m_hex = Converter::lower_case(m_hex);
}

// How many leading bits this shares with a hash in lower-case hex: four for
// each digit before the first that differs, then as many as the two digits
// there share at the top.
size_t HashPrefix::_matching_bits(string_view hash) const {
    const string_view prefix(m_hex);
    const auto differing = mismatch(prefix.begin(), prefix.end(), hash.begin(), hash.end());
    const auto digits = static_cast<size_t>(distance(prefix.begin(), differing.first));
    const auto shared_bits = digits * bits_per_hex_digit;

    if (differing.first == prefix.end() || differing.second == hash.end()) {
        return shared_bits;
    }

    return shared_bits + _leading_clear_bits(_value(*differing.first) ^ _value(*differing.second));
}

// The value of a lower-case hex digit.
unsigned int HashPrefix::_value(char digit) {
    return static_cast<unsigned int>(hex_digits.find(digit));
}

// How many of a digit's four bits are clear, from the top, before the first
// that is set.
size_t HashPrefix::_leading_clear_bits(unsigned int digit) {
    size_t clear_bits = 0;

    for (unsigned int mask = top_bit;
         clear_bits < bits_per_hex_digit && 0U == (digit & mask); mask >>= 1U) {
        ++clear_bits;
    }

    return clear_bits;
}

} // namespace storage
