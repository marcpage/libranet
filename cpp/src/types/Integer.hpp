#pragma once

#include <cctype>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <limits>
#include <string>
#include <vector>

namespace types {

class Integer {
public:
#ifdef __SIZEOF_INT128__
    using Word = std::uint64_t;
    __extension__ using DoubleWord = unsigned __int128;
#else
    using Word = std::uint32_t;
    using DoubleWord = std::uint64_t;
#endif
    static constexpr unsigned int word_bits = std::numeric_limits<Word>::digits;

    // Integer converts implicitly from the built-in integers, as they convert
    // to each other.
    // cppcheck-suppress noExplicitConstructor
    // NOLINTNEXTLINE(*-explicit-constructor)
    Integer(std::int64_t value);
    explicit Integer(const std::string& text);

    [[nodiscard]] bool is_zero() const noexcept;
    [[nodiscard]] bool is_negative() const noexcept;
    [[nodiscard]] int sign() const noexcept;
    [[nodiscard]] std::string to_string() const;
    [[nodiscard]] std::size_t bit_length() const noexcept;

    Integer operator+() const;
    Integer operator-() const;
    Integer operator~() const;
    explicit operator bool() const noexcept;
    Integer& operator++();
    Integer operator++(int);
    Integer& operator--();
    Integer operator--(int);
    Integer& operator+=(const Integer& right);
    Integer& operator-=(const Integer& right);
    Integer& operator*=(const Integer& right);
    Integer& operator/=(const Integer& right);
    Integer& operator%=(const Integer& right);
    Integer& operator&=(const Integer& right);
    Integer& operator|=(const Integer& right);
    Integer& operator^=(const Integer& right);
    Integer& operator<<=(std::size_t shift);
    Integer& operator>>=(std::size_t shift);

    friend Integer operator+(Integer left, const Integer& right);
    friend Integer operator-(Integer left, const Integer& right);
    friend Integer operator*(Integer left, const Integer& right);
    friend Integer operator/(Integer left, const Integer& right);
    friend Integer operator%(Integer left, const Integer& right);
    friend Integer operator&(const Integer& left, const Integer& right);
    friend Integer operator|(const Integer& left, const Integer& right);
    friend Integer operator^(const Integer& left, const Integer& right);
    friend Integer operator<<(Integer left, std::size_t shift);
    friend Integer operator>>(Integer left, std::size_t shift);
    friend bool operator==(const Integer& left, const Integer& right) noexcept;
    friend bool operator!=(const Integer& left, const Integer& right) noexcept;
    friend bool operator<(const Integer& left, const Integer& right) noexcept;
    friend bool operator>(const Integer& left, const Integer& right) noexcept;
    friend bool operator<=(const Integer& left, const Integer& right) noexcept;
    friend bool operator>=(const Integer& left, const Integer& right) noexcept;
    friend std::ostream& operator<<(std::ostream& out_stream, const Integer& value);
    friend std::istream& operator>>(std::istream& in_stream, Integer& value);

    Integer() = default;

private:
    static constexpr Word decimal_base = 10;

    static_assert(sizeof(DoubleWord) >= 2 * sizeof(Word)
                      || (sizeof(DoubleWord) > sizeof(Word)
                          && sizeof(Word) >= sizeof(std::uint64_t)),
                  "DoubleWord must be wide enough to hold product/sum carries between words.");
    static_assert(sizeof(DoubleWord) >= sizeof(std::uint64_t),
                  "DoubleWord must be at least as large as std::uint64_t for safe conversions.");

    bool m_negative = false;
    std::vector<Word> m_magnitude; // little-endian, no zero padding

    void _normalize();
    static int _compare_magnitudes(const std::vector<Word>& left,
                                   const std::vector<Word>& right) noexcept;
    static void _add_magnitudes(std::vector<Word>& left,
                                const std::vector<Word>& right);
    static void _subtract_magnitudes(std::vector<Word>& left,
                                     const std::vector<Word>& right);
    static std::vector<Word> _multiply_magnitudes(const std::vector<Word>& left,
                                                  const std::vector<Word>& right);
    static void _divide_modulo_magnitudes(const std::vector<Word>& numerator,
                                          const std::vector<Word>& denominator,
                                          std::vector<Word>& quotient,
                                          std::vector<Word>& remainder);
    static void _shift_left_magnitude(std::vector<Word>& value, unsigned int shift);
    static void _shift_right_magnitude(std::vector<Word>& value, unsigned int shift);
    static unsigned int _normalization_shift(Word high_word) noexcept;
    static DoubleWord _calculate_estimated_quotient(
        const std::vector<Word>& remainder,
        std::size_t divisor_size,
        std::size_t quotient_index,
        Word divisor_high_word) noexcept;
    static void _execute_long_division_loop(const std::vector<Word>& normalized_divisor,
                                            std::size_t divisor_size,
                                            std::vector<Word>& quotient,
                                            std::vector<Word>& remainder);
    static void _negate_twos_complement(std::vector<Word>& words) noexcept;
    [[nodiscard]] std::vector<Word> _to_twos_complement(std::size_t word_count) const;
    static Integer _from_twos_complement(std::vector<Word> words);
    template<typename Operation>
    static Integer _twos_complement_bitwise(const Integer& left,
                                            const Integer& right,
                                            Operation operation);
};

Integer operator""_i(const char* text, std::size_t /*unused*/);

} // namespace types
