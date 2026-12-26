#pragma once

#include <cstddef>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "Headers.hpp"
#include "Url.hpp"
#include "types/Constants.hpp"
#include "types/Converter.hpp"

namespace http {

class Request {
public:
    // With a Content-Type only when content_type is not empty.
    Request(std::string method, std::string uri, std::string body = "",
            std::string_view content_type = "");

    [[nodiscard]] std::string_view method() const noexcept;
    [[nodiscard]] std::string_view uri() const noexcept;
    // What uri() names, without its query, as sent: not percent-decoded.
    [[nodiscard]] std::string_view path() const;
    // Whether path(), percent-decoded, is parent, or beneath it.
    [[nodiscard]] bool is_at_or_beneath(std::string_view parent) const;
    // As a message names the request.
    [[nodiscard]] std::string method_and_uri() const;
    [[nodiscard]] std::string_view version() const noexcept;

    [[nodiscard]] const Headers& headers() const noexcept;
    Headers& headers() noexcept;

    [[nodiscard]] std::string_view body() const noexcept;
    // Whether Content-Type says the body is JSON, in any case, whatever
    // parameters follow it, such as a charset.
    [[nodiscard]] bool carries_json() const;

    void set_method(std::string new_method);
    void set_uri(std::string new_uri);
    void set_version(std::string new_version);
    void set_body(std::string new_body);

    bool parse_request_line(std::string_view line);
    [[nodiscard]] std::string to_string() const;

    friend std::istream& operator>>(std::istream& in_stream, Request& request);

    Request() = default;

private:
    std::string m_method;
    std::string m_uri;
    std::string m_version = "HTTP/1.1";
    Headers m_headers;
    std::string m_body;
};

inline Request::Request(std::string method, std::string uri, std::string body,
                        std::string_view content_type)
    : m_method(std::move(method))
    , m_uri(std::move(uri))
    , m_body(std::move(body)) {
    if (!content_type.empty()) {
        m_headers.set("Content-Type", std::string(content_type));
    }
}

inline std::string_view Request::method() const noexcept {
    return m_method;
}

inline std::string_view Request::uri() const noexcept {
    return m_uri;
}

inline std::string_view Request::path() const {
    return uri().substr(0, m_uri.find('?'));
}

inline bool Request::is_at_or_beneath(std::string_view parent) const {
    const auto decoded = Url::decode(path(), Url::EncodeContext::UriComponent);

    return decoded == parent || 0 == decoded.rfind(std::string(parent) + '/', 0);
}

inline std::string Request::method_and_uri() const {
    return m_method + " " + m_uri;
}

inline std::string_view Request::version() const noexcept {
    return m_version;
}

inline const Headers& Request::headers() const noexcept {
    return m_headers;
}

inline Headers& Request::headers() noexcept {
    return m_headers;
}

inline std::string_view Request::body() const noexcept {
    return m_body;
}

inline bool Request::carries_json() const {
    const auto field = m_headers.get("Content-Type", "");
    const auto media_type = types::Converter::trimmed(field.substr(0, field.find(';')));

    return types::Converter::lower_case(media_type) == types::json_content_type;
}

inline void Request::set_method(std::string new_method) {
    m_method = std::move(new_method);
}

inline void Request::set_uri(std::string new_uri) {
    m_uri = std::move(new_uri);
}

inline void Request::set_version(std::string new_version) {
    m_version = std::move(new_version);
}

inline void Request::set_body(std::string new_body) {
    m_body = std::move(new_body);
}

inline bool Request::parse_request_line(std::string_view line) {
    line = Headers::trim_trailing_cr(line);

    if (!line.empty() && '\n' == line.back()) {
        line.remove_suffix(1);
        line = Headers::trim_trailing_cr(line);
    }

    line = Headers::trim_whitespace(line);

    if (line.empty()) {
        return false;
    }

    const auto fields = Headers::split_spaces(line, 3);

    if (fields.size() != 3) {
        return false;
    }

    m_method = std::string(fields.at(0));
    m_uri = std::string(fields.at(1));
    m_version = std::string(fields.at(2));
    return true;
}

inline std::string Request::to_string() const {
    constexpr auto formatting_overhead_bytes = 64;
    std::string result;
    result.reserve(m_method.size()
                   + m_uri.size()
                   + m_version.size()
                   + m_body.size()
                   + formatting_overhead_bytes);

    result += m_method;
    result += ' ';
    result += m_uri;
    result += ' ';
    result += m_version;
    result += "\r\n";

    result += m_headers.to_string(); // Already ends with \r\n\r\n
    result += m_body;

    return result;
}

inline std::istream& operator>>(std::istream& in_stream, Request& request) {
    std::string raw_line;

    if (!std::getline(in_stream, raw_line)
        || !request.parse_request_line(raw_line)) {
        in_stream.setstate(std::ios_base::failbit);
        return in_stream;
    }

    if (!(in_stream >> request.m_headers)) {
        return in_stream;
    }

    const auto content_length = request.m_headers.get("Content-Length");

    if (content_length.has_value()) {
        std::size_t body_length = 0;

        try {
            body_length = std::stoull(std::string(content_length.value()));
        } catch (const std::invalid_argument&) {
            in_stream.setstate(std::ios_base::failbit);
            return in_stream;
        } catch (const std::out_of_range&) {
            in_stream.setstate(std::ios_base::failbit);
            return in_stream;
        }

        Headers::read_body(in_stream, body_length, request.m_body);
    } else {
        request.m_body.clear();
    }

    return in_stream;
}

} // namespace http
