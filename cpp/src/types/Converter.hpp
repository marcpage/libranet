#pragma once

#include <array>
#include <cctype>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <vector>

namespace types {

class Converter {
public:
    using Bytes = std::vector<std::byte>;
    [[nodiscard]] static std::string lower_case(std::string_view text);
    [[nodiscard]] static bool equal_ignoring_case(std::string_view left,
                                                  std::string_view right) noexcept;
    [[nodiscard]] static Bytes bytes_of(std::string_view text);
    [[nodiscard]] static std::string text_of(const Bytes& bytes);
    // In lower case, two digits a byte.
    [[nodiscard]] static std::string hex_of(const Bytes& bytes);
    // Of two digits a byte, in either case. Throws std::invalid_argument for
    // any other text.
    [[nodiscard]] static Bytes bytes_of_hex(std::string_view hex_text);
    // In either case. Both throw std::invalid_argument for what is not hex.
    [[nodiscard]] static std::uint64_t hex_digit_value(char hex_digit);
    [[nodiscard]] static std::uint64_t parse_hex(std::string_view hex_text);
    // Of digits alone. Throws std::invalid_argument for any other text, and
    // std::out_of_range for a number too large for Number.
    template<typename Number>
    [[nodiscard]] static Number parse_decimal(std::string_view text);
    // What the four hex digits at cursor in text spell. Moves cursor past
    // them, or throws std::invalid_argument if there are not four.
    [[nodiscard]] static std::uint32_t next_hex4(std::string_view text, std::size_t& cursor);
    // text without the whitespace around it.
    [[nodiscard]] static std::string_view trimmed(std::string_view text);
    // Whether text is in UTF-8 (RFC 3629).
    [[nodiscard]] static bool is_utf8(std::string_view text);
    // Throws std::invalid_argument for a surrogate, or past U+10FFFF.
    [[nodiscard]] static std::string utf8_of(std::uint32_t code_point);
    // The character in UTF-8 at cursor in text. Moves cursor past it, or
    // throws std::invalid_argument if there is none.
    [[nodiscard]] static std::uint32_t next_code_point(std::string_view text, std::size_t& cursor);

    Converter() = delete;
    ~Converter() = delete;
    Converter(const Converter&) = delete;
    Converter& operator=(const Converter&) = delete;
    Converter(Converter&&) = delete;
    Converter& operator=(Converter&&) = delete;

private:
    // The bytes a character in UTF-8 may start with, first_low to first_high;
    // those its second byte may be, second_low to second_high; and how many
    // bytes it takes. The second bytes leave out a character written longer
    // than it need be, one past U+10FFFF, and the surrogates UTF-16 takes:
    // RFC 3629 §4.
    struct Utf8Start {
        unsigned char first_low;
        unsigned char first_high;
        unsigned char second_low;
        unsigned char second_high;
        std::size_t length;
    };

    static constexpr std::array utf8_starts{
        Utf8Start{0x00U, 0x7FU, 0x00U, 0x00U, 1},
        Utf8Start{0xC2U, 0xDFU, 0x80U, 0xBFU, 2},
        Utf8Start{0xE0U, 0xE0U, 0xA0U, 0xBFU, 3},
        Utf8Start{0xE1U, 0xECU, 0x80U, 0xBFU, 3},
        Utf8Start{0xEDU, 0xEDU, 0x80U, 0x9FU, 3},
        Utf8Start{0xEEU, 0xEFU, 0x80U, 0xBFU, 3},
        Utf8Start{0xF0U, 0xF0U, 0x90U, 0xBFU, 4},
        Utf8Start{0xF1U, 0xF3U, 0x80U, 0xBFU, 4},
        Utf8Start{0xF4U, 0xF4U, 0x80U, 0x8FU, 4},
    };
    // What each byte of a character in UTF-8 after its second may be.
    static constexpr unsigned char utf8_tail_low = 0x80U;
    static constexpr unsigned char utf8_tail_high = 0xBFU;
    // The bits of the character that each of those bytes holds.
    static constexpr std::uint32_t utf8_tail_mask = 0x3FU;
    static constexpr unsigned int utf8_tail_bits = 6;

    [[nodiscard]] static bool _is_character(std::uint32_t code_point) noexcept;
    [[nodiscard]] static std::size_t _utf8_length(std::string_view text);
    [[nodiscard]] static bool _has_rest_of(std::string_view text, const Utf8Start& start);
};

template<typename Number>
Number Converter::parse_decimal(std::string_view text) {
    static_assert(std::is_unsigned_v<Number>, "A signed number may have a sign");

    const auto* const first = text.data();
    const auto* const last = std::next(first, static_cast<std::ptrdiff_t>(text.size()));
    Number number = 0;
    const auto [stop, error] = std::from_chars(first, last, number);

    // Even for a number too large, stop is past the last of its digits.
    if (std::errc::invalid_argument == error || stop != last) {
        throw std::invalid_argument("Not a decimal number");
    }

    if (std::errc::result_out_of_range == error) {
        throw std::out_of_range("The decimal number is too large");
    }

    return number;
}

} // namespace types
