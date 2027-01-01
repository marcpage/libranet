#include "ByteRange.hpp"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

#include "Headers.hpp"
#include "logger/Logger.hpp"
#include "types/Constants.hpp"
#include "types/Converter.hpp"

using http::ByteRange;
using http::Headers;
using std::invalid_argument;
using std::min;
using std::nullopt;
using std::numeric_limits;
using std::optional;
using std::out_of_range;
using std::string;
using std::string_view;
using std::to_string;
using std::uint64_t;
using types::Converter;
using types::decimal_digits;

namespace {

using Span = ByteRange::Span;

// The one element of a list parted by commas, or none when it has none, or
// more than one. Empty elements are not counted (RFC 9110 §5.6.1).
optional<string_view> only_element(string_view list) {
    optional<string_view> only;

    while (!list.empty()) {
        const auto comma = min(list.find(','), list.size());
        const auto element = Headers::trim_whitespace(list.substr(0, comma));

        if (!element.empty()) {
            if (only) {
                return nullopt;
            }

            only = element;
        }

        list.remove_prefix(min(comma + 1, list.size()));
    }

    return only;
}

// Whether text holds nothing but digits, as empty text does.
bool is_digits(string_view text) {
    return string_view::npos == text.find_first_not_of(decimal_digits);
}

// The number digits give, 0 for none, or the largest there is for one larger,
// which is past the end of any file alike.
uint64_t number_of(string_view digits) {
    if (digits.empty()) {
        return 0;
    }

    try {
        return Converter::parse_decimal<uint64_t>(digits);
    } catch (const out_of_range& error) {
        lDebug << "Taking a range's position as past the end:" << error.what();
        return numeric_limits<uint64_t>::max();
    }
}

// The bytes of a file that range, "a-b", "a-", or "-n", names, or none when
// it is not one of these, or ends before it starts.
optional<Span> span_of(string_view range, uint64_t file_size) {
    const auto dash = range.find('-');

    if (string_view::npos == dash) {
        return nullopt;
    }

    const auto first_digits = range.substr(0, dash);
    const auto last_digits = range.substr(dash + 1);

    if (!is_digits(first_digits) || !is_digits(last_digits)
        || (first_digits.empty() && last_digits.empty())) {
        return nullopt;
    }

    const auto last = number_of(last_digits);

    // The last bytes of the file, or all of a shorter one.
    if (first_digits.empty()) {
        return Span{file_size - min(last, file_size), file_size};
    }

    const auto first = number_of(first_digits);

    if (!last_digits.empty() && last < first) {
        return nullopt;
    }

    const auto stop = last_digits.empty() || last >= file_size ? file_size : last + 1;

    return Span{min(first, stop), stop};
}

} // namespace

namespace http {

optional<ByteRange> ByteRange::try_parse(string_view text, uint64_t file_size) {
    const auto equals = text.find('=');

    if (string_view::npos == equals) {
        return nullopt;
    }

    // A unit is read whatever its case (RFC 9110 §14.1).
    if (Converter::lower_case(Headers::trim_whitespace(text.substr(0, equals))) != unit) {
        return nullopt;
    }

    const auto range = only_element(text.substr(equals + 1));

    if (!range) {
        return nullopt;
    }

    const auto span = span_of(*range, file_size);

    if (!span) {
        return nullopt;
    }

    return ByteRange(*span, file_size);
}

ByteRange::ByteRange(Span span, uint64_t file_size)
    : m_span(span)
    , m_file_size(file_size) {
    if (span.start > span.stop || span.stop > file_size) {
        throw invalid_argument("A range must be within the file's "
                               + to_string(file_size) + " bytes: "
                               + to_string(span.start) + " up to "
                               + to_string(span.stop));
    }
}

uint64_t ByteRange::start() const noexcept {
    return m_span.start;
}

uint64_t ByteRange::size() const noexcept {
    return m_span.stop - m_span.start;
}

uint64_t ByteRange::file_size() const noexcept {
    return m_file_size;
}

bool ByteRange::is_satisfiable() const noexcept {
    return m_span.start < m_span.stop;
}

string ByteRange::content_range() const {
    const auto whole = "/" + to_string(m_file_size);

    if (!is_satisfiable()) {
        return string(unit) + " *" + whole;
    }

    return string(unit) + " " + to_string(m_span.start) + "-"
           + to_string(m_span.stop - 1) + whole;
}

} // namespace http
