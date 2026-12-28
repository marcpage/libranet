#pragma once

#include <cstddef>
#include <iostream>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "io/IReader.hpp"
#include "io/MeteredReader.hpp"
#include "types/Constants.hpp"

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
    try_parse_header_line(std::string_view line);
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

} // namespace http
