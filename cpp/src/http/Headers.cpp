#include "Headers.hpp"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <iostream>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "HeaderNames.hpp"
#include "Tokens.hpp"
#include "io/IReader.hpp"
#include "io/MeteredReader.hpp"
#include "logger/Logger.hpp"
#include "types/Converter.hpp"

using io::IReader;
using io::LimitExceeded;
using io::MeteredReader;
using std::all_of;
using std::invalid_argument;
using std::lexicographical_compare;
using std::nullopt;
using std::optional;
using std::ostream;
using std::out_of_range;
using std::pair;
using std::size_t;
using std::string;
using std::string_view;
using std::tolower;
using std::vector;
using types::Converter;

namespace http {

bool Headers::CaseInsensitiveLess::operator()(string_view left,
                                              string_view right) const noexcept {
    return lexicographical_compare(
        left.begin(), left.end(),
        right.begin(), right.end(),
        [](unsigned char left_char, unsigned char right_char) {
        return tolower(left_char) < tolower(right_char);
    });
}

// A CR ends a line only with the LF after it. RFC 9112 §2.2 has one alone
// refused, or read as a space, as leaving it in could split the line in two
// where it is written out again.
optional<string> Headers::read_line(IReader& reader) {
    auto line = reader.read_line(IReader::EolAction::MustHaveEol);

    if (line && string::npos != line->find('\r')) {
        throw invalid_argument("A line has a CR within it");
    }

    return line;
}

optional<Headers> Headers::read(IReader& reader) {
    Headers headers;
    string last_key;

    while (true) {
        const auto line = read_line(reader);

        if (!line) {
            return nullopt;
        }

        if (line->empty()) {
            return headers;
        }

        last_key = add_header_line(*line, last_key, headers);
    }
}

optional<string> Headers::read_body(MeteredReader& reader,
                                    size_t length) {
    reader.reset(length);

    const auto body = reader.read_exact(length);

    if (body.size() != length) {
        return nullopt;
    }

    return Converter::text_of(body);
}

string_view Headers::trim_whitespace(string_view text) {
    const auto start = text.find_first_not_of(" \t\r\n");

    if (string_view::npos == start) {
        return {};
    }

    text = text.substr(start);
    const auto end = text.find_last_not_of(" \t\r\n");

    return text.substr(0, end + 1);
}

bool Headers::is_continuation_line(string_view line) noexcept {
    return !line.empty() && (' ' == line.front() || '\t' == line.front());
}

optional<pair<string, string>>
Headers::try_parse_header_line(string_view line) {
    const auto colon_position = line.find(':');

    if (string_view::npos == colon_position) {
        return nullopt;
    }

    return pair(string(line.substr(0, colon_position)),
                string(trim_whitespace(line.substr(colon_position + 1))));
}

string Headers::add_header_line(
    string_view line,
    const string& last_key,
    Headers& headers) {
    if (line.empty()) {
        return {};
    }

    if (is_continuation_line(line)) {
        if (last_key.empty()) {
            throw invalid_argument("Header starts with continuation line: "
                                   + string(line));
        }

        const auto existing_value = headers.get(last_key);

        if (!existing_value.has_value()) {
            throw invalid_argument("Key does not exist: " + string(last_key));
        }

        string updated_value(existing_value.value());
        const string_view cleaned_chunk = trim_whitespace(line);

        // A space only between text, so the value gains none at either end,
        // where reading it back would trim them away.
        if (!cleaned_chunk.empty()) {
            if (!updated_value.empty()) {
                updated_value.append(" ");
            }

            updated_value.append(cleaned_chunk.data(), cleaned_chunk.size());
        }

        headers.set(last_key, updated_value);
        return last_key;
    }

    auto header = try_parse_header_line(line);

    if (!header.has_value()) {
        throw invalid_argument("Missing colon in header line: " + string(line));
    }

    headers.set(header->first, header->second);
    return std::move(header->first);
}

vector<string_view> Headers::split_spaces(string_view text,
                                          size_t max_fields) {
    vector<string_view> fields;

    if (text.empty() || 0 == max_fields) {
        return fields;
    }

    size_t position = 0;

    while (fields.size() + 1 < max_fields && position < text.size()) {
        position = text.find_first_not_of(" \t", position);

        if (string_view::npos == position) {
            break;
        }

        const auto end = text.find_first_of(" \t", position);

        if (string_view::npos == end) {
            fields.push_back(text.substr(position));
            position = string_view::npos;
            break;
        }

        fields.push_back(text.substr(position, end - position));
        position = end;
    }

    // If there is remaining text and we need the final catch-all field
    if (position < text.size() && fields.size() < max_fields) {
        position = text.find_first_not_of(" \t", position);

        if (position != string_view::npos) {
            fields.push_back(text.substr(position));
        }
    }

    return fields;
}

void Headers::set(string_view key, string_view value) {
    m_headers.insert_or_assign(string(key), value);
}

optional<string_view> Headers::get(string_view key) const noexcept {
    const auto header = m_headers.find(key);

    if (header != m_headers.end()) {
        return header->second;
    }

    return nullopt;
}

string_view Headers::get(string_view key,
                         string_view default_value) const noexcept {
    const auto header = m_headers.find(key);

    if (header != m_headers.end()) {
        return header->second;
    }

    return default_value;
}

bool Headers::has(string_view key) const noexcept {
    return m_headers.find(key) != m_headers.end();
}

bool Headers::has_option(string_view key, string_view option) const {
    auto options = get(key, "");

    while (!options.empty()) {
        const auto comma = options.find(',');
        const auto named = trim_whitespace(options.substr(0, comma));

        if (Converter::equal_ignoring_case(named, option)) {
            return true;
        }

        options = string_view::npos == comma ? string_view() : options.substr(comma + 1);
    }

    return false;
}

bool Headers::has_value(string_view key, string_view value) const {
    return has(key)
           && Converter::equal_ignoring_case(trim_whitespace(get(key, "")), value);
}

void Headers::remove(string_view key) {
    const auto header = m_headers.find(key);

    if (header != m_headers.end()) {
        m_headers.erase(header);
    }
}

void Headers::clear() noexcept {
    m_headers.clear();
}

size_t Headers::size() const noexcept {
    return m_headers.size();
}

bool Headers::empty() const noexcept {
    return m_headers.empty();
}

// A length is digits alone (RFC 9110 §8.6). With a Transfer-Encoding, where
// the body ends would not be known (RFC 9112 §6.1).
size_t Headers::body_length(size_t max_bytes) const {
    if (has(transfer_encoding_header)) {
        throw TransferEncoded("A body sent with a Transfer-Encoding cannot be read");
    }

    const auto value = get(content_length_header);

    if (!value.has_value()) {
        return 0;
    }

    size_t length = 0;
    bool fits = true;

    try {
        length = Converter::parse_decimal<size_t>(*value);
    } catch (const invalid_argument& error) {
        lDebug << "Could not read a Content-Length:" << error.what();
        throw invalid_argument("Content-Length is not a length: " + string(*value));
    } catch (const out_of_range& error) {
        lDebug << "Could not read a Content-Length:" << error.what();
        fits = false;
    }

    if (!fits || length > max_bytes) {
        throw LimitExceeded("The body is larger than " + std::to_string(max_bytes)
                            + " bytes");
    }

    return length;
}

bool Headers::is_safe_to_write() const {
    return all_of(m_headers.begin(), m_headers.end(), [](const auto& header) {
        return Tokens::is_token(header.first)
               && string::npos == header.second.find_first_of("\r\n");
    });
}

string Headers::to_string() const {
    constexpr auto average_header_line_size = 32;
    constexpr auto header_newline = "\r\n";
    string result;
    result.reserve(m_headers.size() * average_header_line_size);

    for (const auto& [key, value] : m_headers) {
        result += key;
        result += ": ";
        result += value;
        result += header_newline;
    }

    result += header_newline;
    return result;
}

bool operator==(const Headers& left, const Headers& right) noexcept {
    if (left.size() != right.size()) {
        return false;
    }

    // Since std::map is sorted by CaseInsensitiveLess, if two maps have the
    // same size and equal elements according to the comparator, we can iterate
    // and verify keys/values match case-insensitively.
    auto left_entry = left.m_headers.begin();
    auto right_entry = right.m_headers.begin();

    while (left_entry != left.m_headers.end() && right_entry != right.m_headers.end()) {
        // Keys must be equivalent case-insensitively
        if (!Converter::equal_ignoring_case(left_entry->first, right_entry->first)) {
            return false;
        }

        // Values must match exactly
        if (left_entry->second != right_entry->second) {
            return false;
        }

        ++left_entry;
        ++right_entry;
    }

    return true;
}

bool operator!=(const Headers& left, const Headers& right) noexcept {
    return !(left == right);
}

ostream& operator<<(ostream& out_stream, const Headers& headers) {
    return out_stream << headers.to_string();
}

} // namespace http
