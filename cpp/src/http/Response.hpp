#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "Headers.hpp"
#include "ResponseCode.hpp"
#include "io/MeteredReader.hpp"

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

} // namespace http
