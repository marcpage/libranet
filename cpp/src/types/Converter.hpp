#pragma once

#include <cctype>
#include <charconv>
#include <chrono>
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
    // As above, of size bytes. What is thrown names them as what.
    [[nodiscard]] static Bytes bytes_of_hex(std::string_view hex_text, std::size_t size,
                                            const std::string& what);
    // In either case. Both throw std::invalid_argument for what is not hex.
    [[nodiscard]] static std::uint64_t hex_digit_value(char hex_digit);
    [[nodiscard]] static std::uint64_t parse_hex(std::string_view hex_text);
    // Of digits alone. Throws std::invalid_argument for any other text, and
    // std::out_of_range for a number too large for Number.
    template<typename Number>
    [[nodiscard]] static Number parse_decimal(std::string_view text);
    // Since 1970, with a fraction, as the Python node gives a time. To the
    // microsecond, as a double tells today's apart, but not its nanoseconds.
    template<typename Duration>
    [[nodiscard]] static double
    unix_seconds(std::chrono::time_point<std::chrono::system_clock, Duration> time);
    // What the four hex digits at cursor in text spell. Moves cursor past
    // them, or throws std::invalid_argument if there are not four.
    [[nodiscard]] static std::uint32_t next_hex4(std::string_view text, std::size_t& cursor);
    [[nodiscard]] static std::string_view trimmed(std::string_view text);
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

template<typename Duration>
double Converter::unix_seconds(std::chrono::time_point<std::chrono::system_clock, Duration> time) {
    const auto since_epoch =
        std::chrono::floor<std::chrono::microseconds>(time.time_since_epoch());

    return std::chrono::duration<double>(since_epoch).count();
}

} // namespace types
