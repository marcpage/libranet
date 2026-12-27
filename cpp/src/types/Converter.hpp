#pragma once

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <numeric>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <vector>

#include "Constants.hpp"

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

inline std::string Converter::lower_case(std::string_view text) {
    std::string lower(text);

    std::transform(lower.begin(), lower.end(), lower.begin(), [](char character) {
        return static_cast<char>(std::tolower(static_cast<unsigned char>(character)));
    });
    return lower;
}

inline bool Converter::equal_ignoring_case(std::string_view left,
                                           std::string_view right) noexcept {
    return std::equal(left.begin(), left.end(), right.begin(), right.end(),
                      [](unsigned char left_char, unsigned char right_char) {
        return std::tolower(left_char) == std::tolower(right_char);
    });
}

inline Converter::Bytes Converter::bytes_of(std::string_view text) {
    Bytes bytes(text.size());

    std::transform(text.begin(), text.end(), bytes.begin(),
                   [](char character) { return static_cast<std::byte>(character); });
    return bytes;
}

// Mistaken: cppcheck loses a name that a file is also `using`.
// cppcheck-suppress funcArgNamesDifferentUnnamed
inline std::string Converter::text_of(const Converter::Bytes& bytes) {
    std::string text(bytes.size(), '\0');

    std::transform(bytes.begin(), bytes.end(), text.begin(),
                   [](std::byte byte) { return static_cast<char>(byte); });
    return text;
}

// Mistaken: cppcheck loses a name that a file is also `using`.
// cppcheck-suppress funcArgNamesDifferentUnnamed
inline std::string Converter::hex_of(const Converter::Bytes& bytes) {
    std::string hex;

    hex.reserve(bytes.size() * 2);

    for (const std::byte byte : bytes) {
        const auto value = std::to_integer<unsigned int>(byte);

        hex.push_back(hex_digits.at(value >> bits_per_hex_digit));
        hex.push_back(hex_digits.at(value & hex_digit_mask));
    }

    return hex;
}

inline Converter::Bytes Converter::bytes_of_hex(std::string_view hex_text) {
    constexpr std::size_t digits_per_byte = 2;

    if (hex_text.size() % digits_per_byte != 0) {
        throw std::invalid_argument("Bytes in hex must have two digits each");
    }

    Bytes bytes;

    bytes.reserve(hex_text.size() / digits_per_byte);

    for (std::size_t start = 0; start < hex_text.size(); start += digits_per_byte) {
        bytes.push_back(static_cast<std::byte>(parse_hex(hex_text.substr(start, digits_per_byte))));
    }

    return bytes;
}

inline std::uint64_t Converter::hex_digit_value(char hex_digit) {
    const auto lower = static_cast<char>(std::tolower(static_cast<unsigned char>(hex_digit)));
    const auto value = hex_digits.find(lower);

    // The character is not shown, as it may be from a key.
    if (std::string_view::npos == value) {
        throw std::invalid_argument("Not a hex digit");
    }

    return static_cast<std::uint64_t>(value);
}

inline std::uint64_t Converter::parse_hex(std::string_view hex_text) {
    constexpr auto max_hex_digits = 16;

    if (hex_text.size() > max_hex_digits) {
        throw std::invalid_argument(std::string("Too many digits: "
                                                + std::string(hex_text)
                                                + " ( > " + std::to_string(max_hex_digits) + ")"));
    }

    const auto append_digit = [](std::uint64_t read, char digit) {
        return (read << bits_per_hex_digit) | Converter::hex_digit_value(digit);
    };

    return std::accumulate(hex_text.begin(), hex_text.end(), std::uint64_t{0}, append_digit);
}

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

inline std::uint32_t Converter::next_hex4(std::string_view text, std::size_t& cursor) {
    constexpr std::size_t digit_count = 4;
    const auto digits = text.substr(std::min(cursor, text.size()), digit_count);

    if (digits.size() != digit_count
        || digits.find_first_not_of(hex_digits_either_case) != std::string_view::npos) {
        throw std::invalid_argument("No four hex digits at position " + std::to_string(cursor));
    }

    cursor += digit_count;
    return static_cast<std::uint32_t>(parse_hex(digits));
}

inline std::string_view Converter::trimmed(std::string_view text) {
    constexpr std::string_view whitespace = " \t\n\v\f\r";
    const auto first = text.find_first_not_of(whitespace);

    if (std::string_view::npos == first) {
        return {};
    }

    return text.substr(first, text.find_last_not_of(whitespace) - first + 1);
}

inline bool Converter::is_utf8(std::string_view text) {
    while (!text.empty()) {
        const auto length = _utf8_length(text);

        if (0 == length) {
            return false;
        }

        text.remove_prefix(length);
    }

    return true;
}

inline std::string Converter::utf8_of(std::uint32_t code_point) {
    constexpr std::uint32_t one_byte_end = 0x80;
    constexpr std::uint32_t two_byte_end = 0x800;
    constexpr std::uint32_t three_byte_end = 0x10000;
    constexpr std::uint32_t two_byte_lead = 0xC0;
    constexpr std::uint32_t three_byte_lead = 0xE0;
    constexpr std::uint32_t four_byte_lead = 0xF0;

    if (!_is_character(code_point)) {
        throw std::invalid_argument("Not a character: code point " + std::to_string(code_point));
    }

    std::string text;

    const auto byte = [&text](std::uint32_t value) { text += static_cast<char>(value); };
    const auto tail = [&byte, code_point](unsigned int shift) {
        byte(utf8_tail_low | ((code_point >> shift) & utf8_tail_mask));
    };

    if (code_point < one_byte_end) {
        byte(code_point);
    } else if (code_point < two_byte_end) {
        byte(two_byte_lead | (code_point >> utf8_tail_bits));
        tail(0);
    } else if (code_point < three_byte_end) {
        byte(three_byte_lead | (code_point >> (2 * utf8_tail_bits)));
        tail(utf8_tail_bits);
        tail(0);
    } else {
        byte(four_byte_lead | (code_point >> (3 * utf8_tail_bits)));
        tail(2 * utf8_tail_bits);
        tail(utf8_tail_bits);
        tail(0);
    }

    return text;
}

inline std::uint32_t Converter::next_code_point(std::string_view text, std::size_t& cursor) {
    const auto length = cursor < text.size() ? _utf8_length(text.substr(cursor)) : 0;

    if (0 == length) {
        throw std::invalid_argument("No character in UTF-8 at position " + std::to_string(cursor));
    }

    std::uint32_t first = static_cast<unsigned char>(text.at(cursor));

    // Each byte more that a character takes leaves its first byte one bit
    // less.
    if (length > 1) {
        first &= utf8_tail_mask >> (length - 1);
    }

    const auto tails = text.substr(cursor + 1, length - 1);
    const auto append_tail = [](std::uint32_t read, char tail) {
        return (read << utf8_tail_bits) | (static_cast<unsigned char>(tail) & utf8_tail_mask);
    };

    cursor += length;
    return std::accumulate(tails.begin(), tails.end(), first, append_tail);
}

// Whether UTF-8 has code_point: it has none past U+10FFFF, and none of the
// surrogates UTF-16 takes (RFC 3629 §3).
inline bool Converter::_is_character(std::uint32_t code_point) noexcept {
    constexpr std::uint32_t last_code_point = 0x10FFFF;
    constexpr std::uint32_t surrogates_begin = 0xD800;
    constexpr std::uint32_t surrogates_end = 0xE000;

    return code_point <= last_code_point
           && (code_point < surrogates_begin || surrogates_end <= code_point);
}

// How many bytes the character in UTF-8 that text starts with takes, or 0 if
// it starts with none.
inline std::size_t Converter::_utf8_length(std::string_view text) {
    const auto first = static_cast<unsigned char>(text.at(0));
    const auto* const start = std::find_if(
        utf8_starts.begin(), utf8_starts.end(), [first](const Utf8Start& candidate) {
        return candidate.first_low <= first && first <= candidate.first_high;
    });

    if (utf8_starts.end() == start) {
        return 0;
    }

    return _has_rest_of(text, *start) ? start->length : 0;
}

// Whether text holds the bytes after the first of the character it starts
// with, which start describes.
inline bool Converter::_has_rest_of(std::string_view text, const Utf8Start& start) {
    if (text.size() < start.length) {
        return false;
    }

    for (std::size_t index = 1; index < start.length; ++index) {
        const auto byte = static_cast<unsigned char>(text.at(index));
        const auto low = 1 == index ? start.second_low : utf8_tail_low;
        const auto high = 1 == index ? start.second_high : utf8_tail_high;

        if (byte < low || high < byte) {
            return false;
        }
    }

    return true;
}

} // namespace types
