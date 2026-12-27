#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "HeaderNames.hpp"
#include "Headers.hpp"
#include "ResponseCode.hpp"
#include "io/MeteredReader.hpp"
#include "types/Converter.hpp"

namespace http {

class Response {
public:
    using Limits = Headers::Limits;

    [[nodiscard]] static std::optional<Response> read(io::MeteredReader& reader,
                                                      const Limits& limits);

    [[nodiscard]] std::string_view version() const noexcept;
    [[nodiscard]] const ResponseCode& code() const noexcept;
    [[nodiscard]] std::uint16_t status_code() const noexcept;
    [[nodiscard]] std::string_view reason_phrase() const noexcept;

    [[nodiscard]] const Headers& headers() const noexcept;
    Headers& headers() noexcept;

    [[nodiscard]] std::string_view body() const noexcept;

    void set_version(std::string new_version);
    void set_status_code(std::uint16_t new_status_code);
    void set_status_code(ResponseCode::Status new_status_code);
    void set_reason_phrase(std::string new_reason_phrase);
    void set_body(std::string new_body);
    // Sets the status, the Content-Type, and the body, and leaves the other
    // headers as they are.
    void answer(ResponseCode::Status new_status_code, std::string_view content_type,
                std::string new_body);

    bool parse_status_line(std::string_view line);
    [[nodiscard]] std::string to_string() const;

    Response() = default;

private:
    std::string m_version = "HTTP/1.1";
    ResponseCode m_status{ResponseCode::Status::Ok};
    Headers m_headers;
    std::string m_body;

    [[nodiscard]] std::size_t _body_length(const Limits& limits) const;
};

inline std::string_view Response::version() const noexcept {
    return m_version;
}

inline const ResponseCode& Response::code() const noexcept {
    return m_status;
}

inline std::uint16_t Response::status_code() const noexcept {
    return m_status.code();
}

inline std::string_view Response::reason_phrase() const noexcept {
    return m_status.reason_phrase();
}

inline const Headers& Response::headers() const noexcept {
    return m_headers;
}

inline Headers& Response::headers() noexcept {
    return m_headers;
}

inline std::string_view Response::body() const noexcept {
    return m_body;
}

inline void Response::set_version(std::string new_version) {
    m_version = std::move(new_version);
}

inline void Response::set_status_code(std::uint16_t new_status_code) {
    m_status = ResponseCode(new_status_code);
}

inline void Response::set_status_code(ResponseCode::Status new_status_code) {
    set_status_code(static_cast<std::uint16_t>(new_status_code));
}

inline void Response::set_reason_phrase(std::string new_reason_phrase) {
    m_status = ResponseCode(m_status.code(), std::move(new_reason_phrase));
}

inline void Response::set_body(std::string new_body) {
    m_body = std::move(new_body);
}

inline void Response::answer(ResponseCode::Status new_status_code, std::string_view content_type,
                             std::string new_body) {
    set_status_code(new_status_code);
    m_headers.set(content_type_header, content_type);
    set_body(std::move(new_body));
}

inline bool Response::parse_status_line(std::string_view line) {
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

    if (fields.size() < 2) {
        return false;
    }

    std::uint16_t code_value = 0;

    try {
        code_value = types::Converter::parse_decimal<std::uint16_t>(fields.at(1));
    } catch (const std::invalid_argument&) {
        return false;
    } catch (const std::out_of_range&) {
        return false;
    }

    m_version = std::string(fields.at(0));
    m_status = ResponseCode(code_value, (3 == fields.size())
                                            ? std::string(fields.at(2))
                                            : std::string());
    return true;
}

inline std::string Response::to_string() const {
    constexpr auto formatting_overhead_bytes = 64;

    std::string result;
    result.reserve(m_version.size()
                   + m_status.reason_phrase().size()
                   + m_body.size()
                   + formatting_overhead_bytes);

    result += m_version;
    result += ' ';
    result += std::to_string(m_status.code());

    if (!m_status.reason_phrase().empty()) {
        result += ' ';
        result += std::string(m_status.reason_phrase());
    }

    result += "\r\n";

    result += m_headers.to_string(); // Already ends with \r\n\r\n
    result += m_body;

    return result;
}

inline std::optional<Response> Response::read(io::MeteredReader& reader, const Limits& limits) {
    Response response;

    reader.reset(limits.head_bytes);

    const auto status_line = Headers::read_line(reader);

    if (!status_line) {
        return std::nullopt;
    }

    if (!response.parse_status_line(*status_line)) {
        throw std::invalid_argument("Not an HTTP status line: " + *status_line);
    }

    auto headers = Headers::read(reader);

    if (!headers) {
        return std::nullopt;
    }

    response.m_headers = std::move(*headers);

    auto body = Headers::read_body(reader, response._body_length(limits));

    if (!body) {
        return std::nullopt;
    }

    response.m_body = std::move(*body);
    return response;
}

// The length of the body the headers give, but none for a status that has no
// body.
inline std::size_t Response::_body_length(const Limits& limits) const {
    if (m_status.is_informational() || m_status == ResponseCode::Status::NoContent
        || m_status == ResponseCode::Status::NotModified) {
        return 0;
    }

    return m_headers.body_length(limits.body_bytes);
}

} // namespace http
