#pragma once

#include <algorithm>
#include <cstdint>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

#include "Headers.hpp"
#include "types/Constants.hpp"
#include "types/Converter.hpp"

namespace http {

// The one range of a file's bytes a Range field asks for (RFC 9110 §14.2,
// HttpApi §19), cut at the end of the file.
class ByteRange {
public:
    // The bytes from start up to stop, which is not among them.
    struct Span {
        std::uint64_t start{0};
        std::uint64_t stop{0};
    };

    static constexpr std::string_view field_name = "Range";
    // As Accept-Ranges names it too.
    static constexpr std::string_view unit = "bytes";

    // The range a Range field's value asks for, or none when the field is to
    // be ignored: it names another unit or more than one range, or cannot be
    // read.
    [[nodiscard]] static std::optional<ByteRange> parse(std::string_view text,
                                                        std::uint64_t file_size);

    // Throws std::invalid_argument for a span that is not within the file.
    ByteRange(Span span, std::uint64_t file_size);

    [[nodiscard]] std::uint64_t start() const noexcept;
    [[nodiscard]] std::uint64_t size() const noexcept;
    [[nodiscard]] std::uint64_t file_size() const noexcept;
    // Whether it holds any bytes; one that holds none is answered 416.
    [[nodiscard]] bool is_satisfiable() const noexcept;
    // The Content-Range field's value, for a 206, or for a 416 when the range
    // is not satisfiable.
    [[nodiscard]] std::string content_range() const;

private:
    Span m_span;
    std::uint64_t m_file_size{0};

    [[nodiscard]] static std::optional<std::string_view> _only_element(std::string_view list);
    [[nodiscard]] static std::optional<Span> _span_of(std::string_view range,
                                                      std::uint64_t file_size);
    [[nodiscard]] static bool _is_digits(std::string_view text);
    [[nodiscard]] static std::uint64_t _number_of(std::string_view digits);
};

inline std::optional<ByteRange> ByteRange::parse(std::string_view text, std::uint64_t file_size) {
    const auto equals = text.find('=');

    if (std::string_view::npos == equals) {
        return std::nullopt;
    }

    // A unit is read whatever its case (RFC 9110 §14.1).
    if (types::Converter::lower_case(Headers::trim_whitespace(text.substr(0, equals))) != unit) {
        return std::nullopt;
    }

    const auto range = _only_element(text.substr(equals + 1));

    if (!range) {
        return std::nullopt;
    }

    const auto span = _span_of(*range, file_size);

    if (!span) {
        return std::nullopt;
    }

    return ByteRange(*span, file_size);
}

inline ByteRange::ByteRange(Span span, std::uint64_t file_size)
    : m_span(span)
    , m_file_size(file_size) {
    if (span.start > span.stop || span.stop > file_size) {
        throw std::invalid_argument("A range must be within the file's "
                                    + std::to_string(file_size) + " bytes: "
                                    + std::to_string(span.start) + " up to "
                                    + std::to_string(span.stop));
    }
}

inline std::uint64_t ByteRange::start() const noexcept {
    return m_span.start;
}

inline std::uint64_t ByteRange::size() const noexcept {
    return m_span.stop - m_span.start;
}

inline std::uint64_t ByteRange::file_size() const noexcept {
    return m_file_size;
}

inline bool ByteRange::is_satisfiable() const noexcept {
    return m_span.start < m_span.stop;
}

inline std::string ByteRange::content_range() const {
    const auto whole = "/" + std::to_string(m_file_size);

    if (!is_satisfiable()) {
        return std::string(unit) + " *" + whole;
    }

    return std::string(unit) + " " + std::to_string(m_span.start) + "-"
           + std::to_string(m_span.stop - 1) + whole;
}

// The one element of a list parted by commas, or none when it has none, or
// more than one. Empty elements are not counted (RFC 9110 §5.6.1).
inline std::optional<std::string_view> ByteRange::_only_element(std::string_view list) {
    std::optional<std::string_view> only;

    while (!list.empty()) {
        const auto comma = std::min(list.find(','), list.size());
        const auto element = Headers::trim_whitespace(list.substr(0, comma));

        if (!element.empty()) {
            if (only) {
                return std::nullopt;
            }

            only = element;
        }

        list.remove_prefix(std::min(comma + 1, list.size()));
    }

    return only;
}

// The bytes of a file that range, "a-b", "a-", or "-n", names, or none when
// it is not one of these, or ends before it starts.
inline std::optional<ByteRange::Span> ByteRange::_span_of(std::string_view range,
                                                          std::uint64_t file_size) {
    const auto dash = range.find('-');

    if (std::string_view::npos == dash) {
        return std::nullopt;
    }

    const auto first_digits = range.substr(0, dash);
    const auto last_digits = range.substr(dash + 1);

    if (!_is_digits(first_digits) || !_is_digits(last_digits)
        || (first_digits.empty() && last_digits.empty())) {
        return std::nullopt;
    }

    const auto last = _number_of(last_digits);

    // The last bytes of the file, or all of a shorter one.
    if (first_digits.empty()) {
        return Span{file_size - std::min(last, file_size), file_size};
    }

    const auto first = _number_of(first_digits);

    if (!last_digits.empty() && last < first) {
        return std::nullopt;
    }

    const auto stop = last_digits.empty() || last >= file_size ? file_size : last + 1;

    return Span{std::min(first, stop), stop};
}

// Whether text holds nothing but digits, as empty text does.
inline bool ByteRange::_is_digits(std::string_view text) {
    return std::string_view::npos == text.find_first_not_of(types::decimal_digits);
}

// The number digits give, or the largest there is for one larger, which is
// past the end of any file alike.
inline std::uint64_t ByteRange::_number_of(std::string_view digits) {
    constexpr auto largest = std::numeric_limits<std::uint64_t>::max();
    constexpr std::uint64_t base = types::decimal_digits.size();
    std::uint64_t number = 0;

    for (const char digit : digits) {
        const std::uint64_t value = types::decimal_digits.find(digit);

        if (number > (largest - value) / base) {
            return largest;
        }

        number = (number * base) + value;
    }

    return number;
}

} // namespace http
