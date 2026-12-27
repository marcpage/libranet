#pragma once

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
#include "types/Constants.hpp"
#include "types/Converter.hpp"

namespace http {

class Headers {
public:
    struct CaseInsensitiveLess {
        using is_transparent = void;

        bool operator()(std::string_view left, std::string_view right) const noexcept;
    };

    static constexpr std::size_t default_head_bytes = 64 * types::Kilobyte;
    static constexpr std::size_t default_body_bytes = 1 * types::Megabyte;

    // Of the message the headers are in.
    struct Limits {
        // Line ends included.
        std::size_t head_bytes{default_head_bytes};
        // A larger body is not read.
        std::size_t body_bytes{default_body_bytes};
    };

    // The body is sent with a Transfer-Encoding, as in chunks.
    class TransferEncoded : public std::invalid_argument {
    public:
        using std::invalid_argument::invalid_argument;
    };

    // The next line of a message's head, or nothing if the input ends first.
    // Throws std::invalid_argument for a CR within the line.
    [[nodiscard]] static std::optional<std::string> read_line(io::IReader& reader);
    // Up to the blank line that ends them, or nothing if the input ends first.
    // Throws std::invalid_argument for a line that cannot be read.
    [[nodiscard]] static std::optional<Headers> read(io::IReader& reader);
    // Nothing if the input ends before length bytes.
    [[nodiscard]] static std::optional<std::string> read_body(io::MeteredReader& reader,
                                                              std::size_t length);

    [[nodiscard]] static std::string_view trim_trailing_cr(std::string_view line) noexcept;
    [[nodiscard]] static std::string_view trim_whitespace(std::string_view text);
    [[nodiscard]] static bool is_continuation_line(std::string_view line) noexcept;
    // The name and value line gives, or nothing for a line with no colon.
    [[nodiscard]] static std::optional<std::pair<std::string, std::string>>
    parse_header_line(std::string_view line);
    // Returns the key line set, or added to, for the line after it.
    [[nodiscard]] static std::string add_header_line(std::string_view line,
                                                     const std::string& last_key,
                                                     Headers& headers);
    [[nodiscard]] static std::vector<std::string_view> split_spaces(std::string_view text,
                                                                    std::size_t max_fields);

    void set(std::string_view key, std::string_view value);
    [[nodiscard]] std::optional<std::string_view> get(std::string_view key) const noexcept;
    [[nodiscard]] std::string_view get(std::string_view key,
                                       std::string_view default_value) const noexcept;
    [[nodiscard]] bool has(std::string_view key) const noexcept;
    // Whether the header key, a list set apart by commas, as Connection is,
    // names option, whatever its case.
    [[nodiscard]] bool has_option(std::string_view key, std::string_view option) const;
    // Whether the header key is value, whatever its case and the whitespace
    // around it.
    [[nodiscard]] bool says(std::string_view key, std::string_view value) const;
    void remove(std::string_view key);
    void clear() noexcept;

    [[nodiscard]] std::size_t size() const noexcept;
    [[nodiscard]] bool empty() const noexcept;

    // The length of the message's body: none without a Content-Length. Throws
    // std::invalid_argument for one that is not a length, TransferEncoded, and
    // io::LimitExceeded for more than most_bytes.
    [[nodiscard]] std::size_t body_length(std::size_t most_bytes) const;
    // Whether each header writes as a line of its own: a name that is a token,
    // a colon, and a value with no line break in it.
    [[nodiscard]] bool writes_whole() const;
    [[nodiscard]] std::string to_string() const;

    friend bool operator==(const Headers& left, const Headers& right) noexcept;
    friend bool operator!=(const Headers& left, const Headers& right) noexcept;

    friend std::ostream& operator<<(std::ostream& out_stream, const Headers& headers);

    Headers() = default;

private:
    std::map<std::string, std::string, CaseInsensitiveLess> m_headers;
};

inline bool Headers::CaseInsensitiveLess::operator()(std::string_view left,
                                                     std::string_view right) const noexcept {
    return std::lexicographical_compare(
        left.begin(), left.end(),
        right.begin(), right.end(),
        [](unsigned char left_char, unsigned char right_char) {
        return std::tolower(left_char) < std::tolower(right_char);
    });
}

inline void Headers::set(std::string_view key, std::string_view value) {
    m_headers.insert_or_assign(std::string(key), value);
}

inline std::optional<std::string_view> Headers::get(std::string_view key) const noexcept {
    const auto header = m_headers.find(key);

    if (header != m_headers.end()) {
        return header->second;
    }

    return std::nullopt;
}

inline std::string_view Headers::get(std::string_view key,
                                     std::string_view default_value) const noexcept {
    const auto header = m_headers.find(key);

    if (header != m_headers.end()) {
        return header->second;
    }

    return default_value;
}

inline bool Headers::has(std::string_view key) const noexcept {
    return m_headers.find(key) != m_headers.end();
}

inline bool Headers::has_option(std::string_view key, std::string_view option) const {
    auto options = get(key, "");

    while (!options.empty()) {
        const auto comma = options.find(',');
        const auto named = trim_whitespace(options.substr(0, comma));

        if (types::Converter::equal_ignoring_case(named, option)) {
            return true;
        }

        options = std::string_view::npos == comma ? std::string_view() : options.substr(comma + 1);
    }

    return false;
}

inline bool Headers::says(std::string_view key, std::string_view value) const {
    return has(key)
           && types::Converter::equal_ignoring_case(trim_whitespace(get(key, "")), value);
}

inline void Headers::remove(std::string_view key) {
    const auto header = m_headers.find(key);

    if (header != m_headers.end()) {
        m_headers.erase(header);
    }
}

inline void Headers::clear() noexcept {
    m_headers.clear();
}

inline std::size_t Headers::size() const noexcept {
    return m_headers.size();
}

inline bool Headers::empty() const noexcept {
    return m_headers.empty();
}

inline bool Headers::writes_whole() const {
    return std::all_of(m_headers.begin(), m_headers.end(), [](const auto& header) {
        return Tokens::is_token(header.first)
               && std::string::npos == header.second.find_first_of("\r\n");
    });
}

inline std::string Headers::to_string() const {
    constexpr auto average_header_line_size = 32;
    constexpr auto header_newline = "\r\n";
    std::string result;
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

inline bool operator==(const Headers& left, const Headers& right) noexcept {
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
        if (!types::Converter::equal_ignoring_case(left_entry->first, right_entry->first)) {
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

inline bool operator!=(const Headers& left, const Headers& right) noexcept {
    return !(left == right);
}

inline std::ostream& operator<<(std::ostream& out_stream, const Headers& headers) {
    return out_stream << headers.to_string();
}

// A CR ends a line only with the LF after it. RFC 9112 §2.2 has one alone
// refused, or read as a space, as leaving it in could split the line in two
// where it is written out again.
inline std::optional<std::string> Headers::read_line(io::IReader& reader) {
    auto line = reader.read_line(io::IReader::EolAction::MustHaveEol);

    if (line && std::string::npos != line->find('\r')) {
        throw std::invalid_argument("A line has a CR within it");
    }

    return line;
}

inline std::optional<Headers> Headers::read(io::IReader& reader) {
    Headers headers;
    std::string last_key;

    while (true) {
        const auto line = read_line(reader);

        if (!line) {
            return std::nullopt;
        }

        if (line->empty()) {
            return headers;
        }

        last_key = add_header_line(*line, last_key, headers);
    }
}

inline std::optional<std::string> Headers::read_body(io::MeteredReader& reader,
                                                     std::size_t length) {
    reader.reset(length);

    const auto body = reader.read_exact(length);

    if (body.size() != length) {
        return std::nullopt;
    }

    return types::Converter::text_of(body);
}

// A length is digits alone (RFC 9110 §8.6). With a Transfer-Encoding, where
// the body ends would not be known (RFC 9112 §6.1).
inline std::size_t Headers::body_length(std::size_t most_bytes) const {
    if (has(transfer_encoding_header)) {
        throw TransferEncoded("A body sent with a Transfer-Encoding cannot be read");
    }

    const auto value = get(content_length_header);

    if (!value.has_value()) {
        return 0;
    }

    std::size_t length = 0;
    bool fits = true;

    try {
        length = types::Converter::parse_decimal<std::size_t>(*value);
    } catch (const std::invalid_argument&) {
        throw std::invalid_argument("Content-Length is not a length: " + std::string(*value));
    } catch (const std::out_of_range&) {
        fits = false;
    }

    if (!fits || length > most_bytes) {
        throw io::LimitExceeded("The body is larger than " + std::to_string(most_bytes)
                                + " bytes");
    }

    return length;
}

inline std::string Headers::add_header_line(
    std::string_view line,
    const std::string& last_key,
    Headers& headers) {
    if (line.empty()) {
        return {};
    }

    if (is_continuation_line(line)) {
        if (last_key.empty()) {
            throw std::invalid_argument("Header starts with continuation line: "
                                        + std::string(line));
        }

        const auto existing_value = headers.get(last_key);

        if (!existing_value.has_value()) {
            throw std::invalid_argument("Key does not exist: " + std::string(last_key));
        }

        std::string updated_value(existing_value.value());
        const std::string_view cleaned_chunk = trim_whitespace(line);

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

    auto header = parse_header_line(line);

    if (!header.has_value()) {
        throw std::invalid_argument("Missing colon in header line: " + std::string(line));
    }

    headers.set(header->first, header->second);
    return std::move(header->first);
}

inline std::string_view Headers::trim_trailing_cr(std::string_view line) noexcept {
    if (!line.empty() && '\r' == line.back()) {
        line.remove_suffix(1);
    }

    return line;
}

inline std::string_view Headers::trim_whitespace(std::string_view text) {
    const auto start = text.find_first_not_of(" \t\r\n");

    if (std::string_view::npos == start) {
        return {};
    }

    text = text.substr(start);
    const auto end = text.find_last_not_of(" \t\r\n");

    return text.substr(0, end + 1);
}

inline bool Headers::is_continuation_line(std::string_view line) noexcept {
    return !line.empty() && (' ' == line.front() || '\t' == line.front());
}

inline std::optional<std::pair<std::string, std::string>>
Headers::parse_header_line(std::string_view line) {
    const auto colon_position = line.find(':');

    if (std::string_view::npos == colon_position) {
        return std::nullopt;
    }

    return std::pair(std::string(line.substr(0, colon_position)),
                     std::string(trim_whitespace(line.substr(colon_position + 1))));
}

inline std::vector<std::string_view> Headers::split_spaces(std::string_view text,
                                                           std::size_t max_fields) {
    std::vector<std::string_view> fields;

    if (text.empty() || 0 == max_fields) {
        return fields;
    }

    std::size_t position = 0;

    while (fields.size() + 1 < max_fields && position < text.size()) {
        position = text.find_first_not_of(" \t", position);

        if (std::string_view::npos == position) {
            break;
        }

        const auto end = text.find_first_of(" \t", position);

        if (std::string_view::npos == end) {
            fields.push_back(text.substr(position));
            position = std::string_view::npos;
            break;
        }

        fields.push_back(text.substr(position, end - position));
        position = end;
    }

    // If there is remaining text and we need the final catch-all field
    if (position < text.size() && fields.size() < max_fields) {
        position = text.find_first_not_of(" \t", position);

        if (position != std::string_view::npos) {
            fields.push_back(text.substr(position));
        }
    }

    return fields;
}

} // namespace http
