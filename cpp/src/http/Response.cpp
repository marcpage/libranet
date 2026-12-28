#include "Response.hpp"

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

using http::Response;
using io::MeteredReader;
using std::invalid_argument;
using std::nullopt;
using std::optional;
using std::out_of_range;
using std::size_t;
using std::string;
using std::string_view;
using std::uint16_t;
using types::Converter;

namespace {

// The length of the body response's headers give, but none for a status that
// has no body.
size_t body_length(const Response& response, const Response::Limits& limits) {
    if (response.code().is_bodiless()) {
        return 0;
    }

    return response.headers().body_length(limits.body_bytes);
}

} // namespace

namespace http {

optional<Response> Response::read(MeteredReader& reader, const Limits& limits) {
    Response response;

    reader.reset(limits.head_bytes);

    const auto status_line = Headers::read_line(reader);

    if (!status_line) {
        return nullopt;
    }

    if (!response.try_parse_status_line(*status_line)) {
        throw invalid_argument("Not an HTTP status line: " + *status_line);
    }

    auto headers = Headers::read(reader);

    if (!headers) {
        return nullopt;
    }

    response.m_headers = std::move(*headers);

    auto body = Headers::read_body(reader, body_length(response, limits));

    if (!body) {
        return nullopt;
    }

    response.m_body = std::move(*body);
    return response;
}

string_view Response::version() const noexcept {
    return m_version;
}

const ResponseCode& Response::code() const noexcept {
    return m_status;
}

uint16_t Response::status_code() const noexcept {
    return m_status.code();
}

string_view Response::reason_phrase() const noexcept {
    return m_status.reason_phrase();
}

const Headers& Response::headers() const noexcept {
    return m_headers;
}

Headers& Response::headers() noexcept {
    return m_headers;
}

string_view Response::body() const noexcept {
    return m_body;
}

void Response::set_version(string new_version) {
    m_version = std::move(new_version);
}

void Response::set_status_code(uint16_t new_status_code) {
    m_status = ResponseCode(new_status_code);
}

void Response::set_status_code(ResponseCode::Status new_status_code) {
    set_status_code(static_cast<uint16_t>(new_status_code));
}

void Response::set_reason_phrase(string new_reason_phrase) {
    m_status = ResponseCode(m_status.code(), std::move(new_reason_phrase));
}

void Response::set_body(string new_body) {
    m_body = std::move(new_body);
}

void Response::answer(ResponseCode::Status new_status_code, string_view content_type,
                      string new_body) {
    set_status_code(new_status_code);
    m_headers.set(content_type_header, content_type);
    set_body(std::move(new_body));
}

bool Response::try_parse_status_line(string_view line) {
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

    uint16_t code_value = 0;

    try {
        code_value = Converter::parse_decimal<uint16_t>(fields.at(1));
    } catch (const invalid_argument&) {
        return false;
    } catch (const out_of_range&) {
        return false;
    }

    m_version = string(fields.at(0));
    m_status = ResponseCode(code_value, (3 == fields.size())
                                            ? string(fields.at(2))
                                            : string());
    return true;
}

string Response::to_string() const {
    constexpr auto formatting_overhead_bytes = 64;

    string result;
    result.reserve(m_version.size()
                   + m_status.reason_phrase().size()
                   + m_body.size()
                   + formatting_overhead_bytes);

    result += m_version;
    result += ' ';
    result += std::to_string(m_status.code());

    if (!m_status.reason_phrase().empty()) {
        result += ' ';
        result += string(m_status.reason_phrase());
    }

    result += "\r\n";

    result += m_headers.to_string(); // Already ends with \r\n\r\n
    result += m_body;

    return result;
}

} // namespace http
