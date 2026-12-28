#include "Integer.hpp"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <iostream>
#include <iterator>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using std::advance;
using std::bit_and;
using std::bit_or;
using std::bit_xor;
using std::domain_error;
using std::int64_t;
using std::invalid_argument;
using std::ios_base;
using std::isdigit;
using std::istream;
using std::max;
using std::min;
using std::numeric_limits;
using std::ostream;
using std::ostringstream;
using std::reverse;
using std::size_t;
using std::string;
using std::string_view;
using std::transform;
using std::uint64_t;
using std::vector;
using types::Integer;

namespace {

using DoubleWord = Integer::DoubleWord;
using Word = Integer::Word;

constexpr auto word_bits = Integer::word_bits;

// The word arithmetic indexes words with operator[], unchecked: each index
// is bounded by its loop, and the inner loops of multiplication and division
// would pay for a check on every word. In the tests, the Debug builds'
// standard library checks and the sanitizers catch an index out of range.
// NOLINTBEGIN(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access)
int compare_magnitudes(const vector<Word>& left, const vector<Word>& right) noexcept {
    if (left.size() != right.size()) {
        return left.size() < right.size() ? -1 : 1;
    }

    for (size_t word_index = left.size(); word_index-- > 0;) {
        if (left[word_index] != right[word_index]) {
            return left[word_index] < right[word_index] ? -1 : 1;
        }
    }

    return 0;
}

void add_magnitudes(vector<Word>& left, const vector<Word>& right) {
    const auto word_count = max(left.size(), right.size());

    left.resize(word_count, 0);
    Word carry = 0;

    for (size_t word_index = 0; word_index < word_count; ++word_index) {
        const auto sum =
            static_cast<DoubleWord>(left[word_index])
            + (word_index < right.size() ? right[word_index] : 0)
            + carry;

        left[word_index] = static_cast<Word>(sum);
        carry = static_cast<Word>(sum >> word_bits);
    }

    if (carry != 0U) {
        left.push_back(carry);
    }
}

void subtract_magnitudes(vector<Word>& left, const vector<Word>& right) {
    Word borrow = 0;

    for (size_t word_index = 0; word_index < left.size(); ++word_index) {
        const auto difference = static_cast<DoubleWord>(left[word_index])
                                - (word_index < right.size() ? right[word_index] : 0) - borrow;

        left[word_index] = static_cast<Word>(difference);
        borrow = (difference >> word_bits) != 0U ? 1 : 0;
    }
}

vector<Word> multiply_magnitudes(const vector<Word>& left, const vector<Word>& right) {
    if (left.empty() || right.empty()) {
        return {};
    }

    vector<Word> result(left.size() + right.size(), 0);

    for (size_t left_index = 0; left_index < left.size(); ++left_index) {
        DoubleWord carry = 0;

        for (size_t right_index = 0; right_index < right.size(); ++right_index) {
            carry += (static_cast<DoubleWord>(left[left_index])
                      * right[right_index])
                     + result[left_index + right_index];
            result[left_index + right_index] = static_cast<Word>(carry);
            carry >>= word_bits;
        }

        result[left_index + right.size()] = static_cast<Word>(carry);
    }

    while (!result.empty() && 0 == result.back()) {
        result.pop_back();
    }

    return result;
}

unsigned int normalization_shift(Word high_word) noexcept {
    unsigned int shift = 0;

    while (0 == (high_word & (static_cast<Word>(1) << (word_bits - 1)))) {
        high_word <<= 1U;
        ++shift;
    }

    return shift;
}

DoubleWord calculate_estimated_quotient(const vector<Word>& remainder, size_t divisor_size,
                                        size_t quotient_index, Word divisor_high_word) noexcept {
    DoubleWord estimated_quotient = 0;

    if (remainder.size() > divisor_size + quotient_index) {
        estimated_quotient = (static_cast<DoubleWord>(remainder[divisor_size + quotient_index])
                              << word_bits)
                             | remainder[divisor_size + quotient_index - 1];
        estimated_quotient /= divisor_high_word;
    } else if (remainder.size() == divisor_size + quotient_index) {
        estimated_quotient = remainder[divisor_size + quotient_index - 1]
                             / divisor_high_word;
    }

    const auto max_word = static_cast<DoubleWord>(numeric_limits<Word>::max());

    estimated_quotient = min(estimated_quotient, max_word);

    return estimated_quotient;
}

void execute_long_division_loop(const vector<Word>& normalized_divisor, size_t divisor_size,
                                vector<Word>& quotient, vector<Word>& remainder) {
    for (size_t quotient_index = quotient.size(); quotient_index-- > 0;) {
        auto estimated_quotient = calculate_estimated_quotient(
            remainder,
            divisor_size,
            quotient_index,
            normalized_divisor.back());
        auto product = multiply_magnitudes(normalized_divisor,
                                           {static_cast<Word>(estimated_quotient)});

        product.insert(product.begin(), quotient_index, 0);

        // Adjust estimated_quotient if the trial product is too large
        while (compare_magnitudes(remainder, product) < 0) {
            --estimated_quotient;
            product = multiply_magnitudes(normalized_divisor,
                                          {static_cast<Word>(estimated_quotient)});
            product.insert(product.begin(), quotient_index, 0);
        }

        subtract_magnitudes(remainder, product);

        while (!remainder.empty() && 0 == remainder.back()) {
            remainder.pop_back();
        }

        quotient[quotient_index] = static_cast<Word>(estimated_quotient);
    }
}

void shift_left_magnitude(vector<Word>& value, unsigned int shift) {
    if (0 == shift || value.empty()) {
        return;
    }

    const unsigned int word_shift = shift / word_bits;
    const unsigned int bit_shift = shift % word_bits;

    if (word_shift != 0U) {
        value.insert(value.begin(), word_shift, 0);
    }

    if (bit_shift != 0U) {
        Word carry = 0;

        for (Word& word : value) {
            const Word next = word >> (word_bits - bit_shift);

            word = (word << bit_shift) | carry;
            carry = next;
        }

        if (carry != 0U) {
            value.push_back(carry);
        }
    }
}

void shift_right_magnitude(vector<Word>& value, unsigned int shift) {
    if (0 == shift || value.empty()) {
        return;
    }

    const unsigned int word_shift = shift / word_bits;
    const unsigned int bit_shift = shift % word_bits;

    if (word_shift != 0U) {
        if (word_shift >= value.size()) {
            value.clear();
            return;
        }

        value.erase(value.begin(), value.begin() + word_shift);
    }

    if (bit_shift != 0U) {
        Word carry = 0;

        for (size_t word_index = value.size(); word_index-- > 0;) {
            const Word next = value[word_index] << (word_bits - bit_shift);

            value[word_index] = (value[word_index] >> bit_shift) | carry;
            carry = next;
        }
    }

    while (!value.empty() && 0 == value.back()) {
        value.pop_back();
    }
}

void divide_modulo_magnitudes(const vector<Word>& numerator, const vector<Word>& denominator,
                              vector<Word>& quotient, vector<Word>& remainder) {
    if (denominator.empty()) {
        throw domain_error("Integer: division by zero");
    }

    if (compare_magnitudes(numerator, denominator) < 0) {
        quotient.clear();
        remainder = numerator;
        return;
    }

    remainder = numerator;
    quotient.assign(numerator.size() - denominator.size() + 1, 0);

    const auto divisor_size = denominator.size();

    // 1. Normalize divisor and remainder
    const auto shift = normalization_shift(denominator.back());
    auto normalized_divisor = denominator;

    shift_left_magnitude(remainder, shift);
    shift_left_magnitude(normalized_divisor, shift);

    // 2. Long division digit loop (delegated)
    execute_long_division_loop(normalized_divisor, divisor_size, quotient, remainder);

    // 3. Denormalize remainder and clean up trailing zeros
    shift_right_magnitude(remainder, shift);

    while (!quotient.empty() && 0 == quotient.back()) {
        quotient.pop_back();
    }

    while (!remainder.empty() && 0 == remainder.back()) {
        remainder.pop_back();
    }
}
// NOLINTEND(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access)

// -x == ~x + 1, where the 1 carries up through each word that was zero.
void negate_twos_complement(vector<Word>& words) noexcept {
    bool carry = true;

    for (Word& word : words) {
        const bool next_carry = carry && 0U == word;

        word = ~word + static_cast<Word>(carry);
        carry = next_carry;
    }
}

// The low word_count words of the two's complement form of magnitude, below
// zero if negative.
vector<Word> to_twos_complement(const vector<Word>& magnitude, bool negative,
                                size_t word_count) {
    auto words = magnitude;

    words.resize(word_count, 0);

    if (negative) {
        negate_twos_complement(words);
    }

    return words;
}

} // namespace

namespace types {

Integer Integer::parse(string_view text) {
    if (text.empty()) {
        throw invalid_argument("Integer: empty string");
    }

    Integer value;

    value.m_negative = '-' == text.at(0);

    const size_t numeric_start = value.m_negative || '+' == text.at(0) ? 1 : 0;

    if (numeric_start == text.size()) {
        throw invalid_argument("Integer: no digits");
    }

    for (auto position = numeric_start; position < text.size(); ++position) {
        const auto digit = text.at(position);

        if (0 == isdigit(static_cast<unsigned char>(digit))) {
            throw invalid_argument("Integer: invalid character");
        }

        auto carry = static_cast<Word>(digit - '0');

        for (Word& word : value.m_magnitude) {
            const DoubleWord scaled =
                (static_cast<DoubleWord>(word) * decimal_base) + carry;

            word = static_cast<Word>(scaled);
            carry = static_cast<Word>(scaled >> word_bits);
        }

        if (carry != 0U) {
            value.m_magnitude.push_back(carry);
        }
    }

    value._normalize();
    return value;
}

Integer::Integer(int64_t value) {
    if (0 == value) {
        return;
    }

    if (value < 0) {
        // Careful with LLONG_MIN
        uint64_t unsigned_value = static_cast<uint64_t>(-(value + 1))
                                  + 1;
        m_negative = true;

        while (unsigned_value > 0) {
            m_magnitude.push_back(static_cast<Word>(unsigned_value));

            if constexpr (word_bits < numeric_limits<decltype(unsigned_value)>::digits) {
                unsigned_value >>= word_bits;
            } else {
                break;
            }
        }
    } else {
        auto unsigned_value = static_cast<uint64_t>(value);

        while (unsigned_value > 0) {
            m_magnitude.push_back(static_cast<Word>(unsigned_value));

            if constexpr (word_bits < numeric_limits<decltype(unsigned_value)>::digits) {
                unsigned_value >>= word_bits;
            } else {
                break;
            }
        }
    }

    _normalize();
}

bool Integer::is_zero() const noexcept {
    return m_magnitude.empty();
}

bool Integer::is_negative() const noexcept {
    return m_negative;
}

int Integer::sign() const noexcept {
    if (is_zero()) {
        return 0;
    }

    return m_negative ? -1 : 1;
}

string Integer::to_string() const {
    ostringstream output_stream;

    output_stream << *this;
    return output_stream.str();
}

size_t Integer::bit_length() const noexcept {
    if (is_zero()) {
        return 0;
    }

    auto bits = (m_magnitude.size() - 1) * word_bits;
    auto high = m_magnitude.back();

    while (high != 0U) {
        high >>= 1U;
        ++bits;
    }

    return bits;
}

Integer Integer::operator+() const {
    return *this;
}

Integer Integer::operator-() const {
    Integer value = *this;

    if (!value.is_zero()) {
        value.m_negative = !value.m_negative;
    }

    return value;
}

Integer Integer::operator~() const {
    // ~x == -x - 1
    return -(*this) - Integer(1);
}

Integer::operator bool() const noexcept {
    return !is_zero();
}

Integer& Integer::operator++() {
    *this += Integer(1);
    return *this;
}

Integer Integer::operator++(int) {
    Integer value = *this;
    ++*this;
    return value;
}

Integer& Integer::operator--() {
    *this -= Integer(1);
    return *this;
}

Integer Integer::operator--(int) {
    Integer value = *this;
    --*this;
    return value;
}

Integer& Integer::operator+=(const Integer& right) {
    if (right.is_zero()) {
        return *this;
    }

    if (is_zero()) {
        *this = right;
        return *this;
    }

    if (m_negative == right.m_negative) {
        add_magnitudes(m_magnitude, right.m_magnitude);
    } else {
        const auto comparison = compare_magnitudes(m_magnitude, right.m_magnitude);

        if (0 == comparison) {
            m_magnitude.clear();
            m_negative = false;
        } else if (comparison > 0) {
            subtract_magnitudes(m_magnitude, right.m_magnitude);
        } else {
            // Assigned, not made as a copy, which GCC 13 mistakes for a read
            // of a null pointer where operator-=() inlines this.
            vector<Word> difference;

            difference = right.m_magnitude;
            subtract_magnitudes(difference, m_magnitude);
            m_magnitude = std::move(difference);
            m_negative = right.m_negative;
        }
    }

    _normalize();
    return *this;
}

Integer& Integer::operator-=(const Integer& right) {
    return *this += -right;
}

Integer& Integer::operator*=(const Integer& right) {
    if (is_zero() || right.is_zero()) {
        m_magnitude.clear();
        m_negative = false;
        return *this;
    }

    m_magnitude = multiply_magnitudes(m_magnitude, right.m_magnitude);
    m_negative = m_negative != right.m_negative;
    _normalize();
    return *this;
}

Integer& Integer::operator/=(const Integer& right) {
    if (right.is_zero()) {
        throw domain_error("Integer: division by zero");
    }

    if (is_zero()) {
        return *this;
    }

    vector<Word> quotient;
    vector<Word> remainder;

    divide_modulo_magnitudes(m_magnitude, right.m_magnitude, quotient, remainder);
    m_magnitude = std::move(quotient);
    m_negative = m_negative != right.m_negative;
    _normalize();
    return *this;
}

Integer& Integer::operator%=(const Integer& right) {
    if (right.is_zero()) {
        throw domain_error("Integer: division by zero");
    }

    if (is_zero()) {
        return *this;
    }

    vector<Word> quotient;
    vector<Word> remainder;

    divide_modulo_magnitudes(m_magnitude, right.m_magnitude, quotient, remainder);
    m_magnitude = std::move(remainder);
    // Remainder keeps the sign of the dividend (C++ toward-zero rule)
    _normalize();
    return *this;
}

Integer& Integer::operator&=(const Integer& right) {
    *this = *this & right;
    return *this;
}

Integer& Integer::operator|=(const Integer& right) {
    *this = *this | right;
    return *this;
}

Integer& Integer::operator^=(const Integer& right) {
    *this = *this ^ right;
    return *this;
}

Integer& Integer::operator<<=(size_t shift) {
    if (is_zero() || 0 == shift) {
        return *this;
    }

    const auto word_shift = shift / word_bits;
    const auto bit_shift = static_cast<unsigned int>(shift % word_bits);

    if (word_shift != 0U) {
        m_magnitude.insert(m_magnitude.begin(), word_shift, 0);
    }

    if (bit_shift != 0U) {
        Word carry = 0;

        for (Word& word : m_magnitude) {
            const auto next = word >> (word_bits - bit_shift);

            word = (word << bit_shift) | carry;
            carry = next;
        }

        if (carry != 0U) {
            m_magnitude.push_back(carry);
        }
    }

    _normalize();
    return *this;
}

// Word arithmetic, unchecked as above.
// NOLINTBEGIN(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access)
Integer& Integer::operator>>=(size_t shift) {
    if (is_zero() || 0 == shift) {
        return *this;
    }

    const auto word_shift = shift / word_bits;
    const auto bit_shift = static_cast<unsigned int>(shift % word_bits);

    if (word_shift >= m_magnitude.size()) {
        m_magnitude.clear();
        m_negative = false;
        return *this;
    }

    if (word_shift != 0U) {
        auto first_kept = m_magnitude.begin();

        advance(first_kept, word_shift);
        m_magnitude.erase(m_magnitude.begin(), first_kept);
    }

    if (bit_shift != 0U) {
        Word carry = 0;

        for (auto word_index = m_magnitude.size(); word_index-- > 0;) {
            const auto next = m_magnitude[word_index] << (word_bits - bit_shift);

            m_magnitude[word_index] = (m_magnitude[word_index] >> bit_shift) | carry;
            carry = next;
        }
    }

    _normalize();
    // Note: this is left logical right shift of the magnitude.
    // A full arithmetic right shift for negative values is not implemented.
    return *this;
}

Integer operator+(Integer left, const Integer& right) {
    left += right;
    return left;
}

Integer operator-(Integer left, const Integer& right) {
    left -= right;
    return left;
}

Integer operator*(Integer left, const Integer& right) {
    left *= right;
    return left;
}

Integer operator/(Integer left, const Integer& right) {
    left /= right;
    return left;
}

Integer operator%(Integer left, const Integer& right) {
    left %= right;
    return left;
}

Integer Integer::_from_twos_complement(vector<Word> words) {
    Integer result;

    result.m_negative = !words.empty() && (words.back() >> (word_bits - 1U)) != 0U;

    if (result.m_negative) {
        negate_twos_complement(words);
    }

    result.m_magnitude = std::move(words);
    result._normalize();
    return result;
}

// Applies operation to the infinite two's complement forms of left and right.
// One word more than the wider operand leaves room for the sign, so each top
// word is all zeros or all ones, as is the top word of the result.
template<typename Operation>
Integer Integer::_twos_complement_bitwise(const Integer& left,
                                          const Integer& right,
                                          Operation operation) {
    const auto word_count = max(left.m_magnitude.size(), right.m_magnitude.size()) + 1U;
    auto words = to_twos_complement(left.m_magnitude, left.m_negative, word_count);
    const auto right_words = to_twos_complement(right.m_magnitude, right.m_negative, word_count);

    transform(words.begin(), words.end(), right_words.begin(), words.begin(), operation);
    return _from_twos_complement(std::move(words));
}

Integer operator&(const Integer& left, const Integer& right) {
    if (left.m_negative || right.m_negative) {
        return Integer::_twos_complement_bitwise(left, right, bit_and<>());
    }

    Integer result;

    const auto word_count = min(left.m_magnitude.size(),
                                right.m_magnitude.size());

    result.m_magnitude.resize(word_count);

    for (size_t word_index = 0; word_index < word_count; ++word_index) {
        result.m_magnitude[word_index] = left.m_magnitude[word_index]
                                         & right.m_magnitude[word_index];
    }

    result._normalize();
    return result;
}

Integer operator|(const Integer& left, const Integer& right) {
    if (left.m_negative || right.m_negative) {
        return Integer::_twos_complement_bitwise(left, right, bit_or<>());
    }

    Integer result;

    const auto word_count = max(left.m_magnitude.size(),
                                right.m_magnitude.size());

    result.m_magnitude.resize(word_count, 0);

    for (size_t word_index = 0; word_index < word_count; ++word_index) {
        const auto left_value = word_index < left.m_magnitude.size()
                                    ? left.m_magnitude[word_index]
                                    : static_cast<Integer::Word>(0);
        const auto right_value = word_index < right.m_magnitude.size()
                                     ? right.m_magnitude[word_index]
                                     : static_cast<Integer::Word>(0);

        result.m_magnitude[word_index] = left_value | right_value;
    }

    result._normalize();
    return result;
}

Integer operator^(const Integer& left, const Integer& right) {
    if (left.m_negative || right.m_negative) {
        return Integer::_twos_complement_bitwise(left, right, bit_xor<>());
    }

    Integer result;
    const auto word_count = max(left.m_magnitude.size(), right.m_magnitude.size());

    result.m_magnitude.resize(word_count, 0);

    for (size_t word_index = 0; word_index < word_count; ++word_index) {
        const auto left_value = word_index < left.m_magnitude.size()
                                    ? left.m_magnitude[word_index]
                                    : static_cast<Integer::Word>(0);
        const auto right_value = word_index < right.m_magnitude.size()
                                     ? right.m_magnitude[word_index]
                                     : static_cast<Integer::Word>(0);

        result.m_magnitude[word_index] = left_value ^ right_value;
    }

    result._normalize();
    return result;
}
// NOLINTEND(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access)

Integer operator<<(Integer left, size_t shift) {
    left <<= shift;
    return left;
}

Integer operator>>(Integer left, size_t shift) {
    left >>= shift;
    return left;
}

bool operator==(const Integer& left, const Integer& right) noexcept {
    return left.m_negative == right.m_negative && left.m_magnitude == right.m_magnitude;
}

bool operator!=(const Integer& left, const Integer& right) noexcept {
    return !(left == right);
}

bool operator<(const Integer& left, const Integer& right) noexcept {
    if (left.m_negative != right.m_negative) {
        return left.m_negative;
    }

    const auto comparison = compare_magnitudes(left.m_magnitude, right.m_magnitude);

    return left.m_negative ? (comparison > 0) : (comparison < 0);
}

bool operator>(const Integer& left, const Integer& right) noexcept {
    return right < left;
}

bool operator<=(const Integer& left, const Integer& right) noexcept {
    return !(right < left);
}

bool operator>=(const Integer& left, const Integer& right) noexcept {
    return !(left < right);
}

// Word arithmetic, unchecked as above.
// NOLINTBEGIN(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access)
ostream& operator<<(ostream& out_stream, const Integer& value) {
    if (value.is_zero()) {
        return out_stream << '0';
    }

    if (value.m_negative) {
        out_stream << '-';
    }

    auto remaining = value.m_magnitude;
    string digits;

    while (!remaining.empty()) {
        Integer::Word remainder = 0;

        for (auto word_index = remaining.size(); word_index-- > 0;) {
            const Integer::DoubleWord current =
                (static_cast<Integer::DoubleWord>(remainder) << Integer::word_bits)
                | remaining[word_index];

            remaining[word_index] = static_cast<Integer::Word>(current / Integer::decimal_base);
            remainder = static_cast<Integer::Word>(current % Integer::decimal_base);
        }

        digits.push_back(static_cast<char>('0' + remainder));

        while (!remaining.empty() && 0 == remaining.back()) {
            remaining.pop_back();
        }
    }

    reverse(digits.begin(), digits.end());
    return out_stream << digits;
}
// NOLINTEND(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access)

istream& operator>>(istream& in_stream, Integer& value) {
    string text;

    in_stream >> text;

    if (in_stream) {
        try {
            value = Integer::parse(text);
        } catch (const domain_error&) {
            in_stream.setstate(ios_base::failbit);
        } catch (const invalid_argument&) {
            in_stream.setstate(ios_base::failbit);
        }
    }

    return in_stream;
}

void Integer::_normalize() {
    while (!m_magnitude.empty() && 0 == m_magnitude.back()) {
        m_magnitude.pop_back();
    }

    if (m_magnitude.empty()) {
        m_negative = false; // zero is never negative
    }
}

Integer operator""_i(const char* text, size_t /*unused*/) {
    return Integer::parse(text);
}

} // namespace types
