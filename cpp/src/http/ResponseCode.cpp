#include "ResponseCode.hpp"

#include <cstdint>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

using std::optional;
using std::ostream;
using std::string;
using std::string_view;
using std::uint16_t;

namespace http {

ResponseCode::ResponseCode(Status status, optional<string> custom_reason)
    : m_status(status), m_custom_reason(std::move(custom_reason)) {}

// A code that Status does not name is kept as it is: HTTP allows any
// three-digit code, and one not known is taken by its class (RFC 9110,
// section 15), as the helpers do.
ResponseCode::ResponseCode(uint16_t code, optional<string> custom_reason)
    // NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange)
    : m_status(static_cast<Status>(code)), m_custom_reason(std::move(custom_reason)) {}

ResponseCode::Status ResponseCode::status() const noexcept {
    return m_status;
}

uint16_t ResponseCode::code() const noexcept {
    return static_cast<uint16_t>(m_status);
}

string_view ResponseCode::reason_phrase() const noexcept {
    if (m_custom_reason.has_value()) {
        return *m_custom_reason;
    }

    return default_reason_phrase(m_status);
}

bool ResponseCode::is_informational() const noexcept {
    const auto number = code();

    return number >= informational_start && number < success_start;
}

bool ResponseCode::is_success() const noexcept {
    const auto number = code();

    return number >= success_start && number < redirection_start;
}

bool ResponseCode::is_redirection() const noexcept {
    const auto number = code();

    return number >= redirection_start && number < client_error_start;
}

bool ResponseCode::is_client_error() const noexcept {
    const auto number = code();

    return number >= client_error_start && number < server_error_start;
}

bool ResponseCode::is_server_error() const noexcept {
    const auto number = code();

    return number >= server_error_start && number < server_error_end;
}

bool ResponseCode::is_error() const noexcept {
    return is_client_error() || is_server_error();
}

bool ResponseCode::is_bodiless() const noexcept {
    return is_informational() || Status::NoContent == m_status || Status::NotModified == m_status;
}

string_view ResponseCode::default_reason_phrase(Status status) noexcept {
    switch (status) {
        // 1xx
        case Status::Continue: return "Continue";
        case Status::SwitchingProtocols: return "Switching Protocols";
        case Status::Processing: return "Processing";
        case Status::EarlyHints: return "Early Hints";

        // 2xx
        case Status::Ok: return "OK";
        case Status::Created: return "Created";
        case Status::Accepted: return "Accepted";
        case Status::NonAuthoritativeInformation: return "Non-Authoritative Information";
        case Status::NoContent: return "No Content";
        case Status::ResetContent: return "Reset Content";
        case Status::PartialContent: return "Partial Content";
        case Status::MultiStatus: return "Multi-Status";

        // 3xx
        case Status::MultipleChoices: return "Multiple Choices";
        case Status::MovedPermanently: return "Moved Permanently";
        case Status::Found: return "Found";
        case Status::SeeOther: return "See Other";
        case Status::NotModified: return "Not Modified";
        case Status::UseProxy: return "Use Proxy";
        case Status::TemporaryRedirect: return "Temporary Redirect";
        case Status::PermanentRedirect: return "Permanent Redirect";

        // 4xx
        case Status::BadRequest: return "Bad Request";
        case Status::Unauthorized: return "Unauthorized";
        case Status::PaymentRequired: return "Payment Required";
        case Status::Forbidden: return "Forbidden";
        case Status::NotFound: return "Not Found";
        case Status::MethodNotAllowed: return "Method Not Allowed";
        case Status::NotAcceptable: return "Not Acceptable";
        case Status::ProxyAuthenticationRequired: return "Proxy Authentication Required";
        case Status::RequestTimeout: return "Request Timeout";
        case Status::Conflict: return "Conflict";
        case Status::Gone: return "Gone";
        case Status::LengthRequired: return "Length Required";
        case Status::PreconditionFailed: return "Precondition Failed";
        case Status::PayloadTooLarge: return "Payload Too Large";
        case Status::UriTooLong: return "URI Too Long";
        case Status::UnsupportedMediaType: return "Unsupported Media Type";
        case Status::RangeNotSatisfiable: return "Range Not Satisfiable";
        case Status::ExpectationFailed: return "Expectation Failed";
        case Status::ImATeapot: return "I'm a teapot";
        case Status::UnprocessableEntity: return "Unprocessable Entity";
        case Status::TooManyRequests: return "Too Many Requests";
        case Status::RequestHeaderFieldsTooLarge: return "Request Header Fields Too Large";

        // 5xx
        case Status::InternalServerError: return "Internal Server Error";
        case Status::NotImplemented: return "Not Implemented";
        case Status::BadGateway: return "Bad Gateway";
        case Status::ServiceUnavailable: return "Service Unavailable";
        case Status::GatewayTimeout: return "Gateway Timeout";
        case Status::HttpVersionNotSupported: return "HTTP Version Not Supported";
        case Status::VariantAlsoNegotiates: return "Variant Also Negotiates";
        case Status::InsufficientStorage: return "Insufficient Storage";
        case Status::LoopDetected: return "Loop Detected";
        case Status::NotExtended: return "Not Extended";
        case Status::NetworkAuthenticationRequired: return "Network Authentication Required";

        default: return "Unknown Status Code";
    }
}

string_view ResponseCode::default_reason_phrase(uint16_t code) noexcept {
    return default_reason_phrase(static_cast<Status>(code));
}

bool operator==(const ResponseCode& left, const ResponseCode& right) noexcept {
    return left.code() == right.code();
}

bool operator!=(const ResponseCode& left, const ResponseCode& right) noexcept {
    return !(left == right);
}

bool operator==(const ResponseCode& left, ResponseCode::Status right) noexcept {
    return left.status() == right;
}

bool operator!=(const ResponseCode& left, ResponseCode::Status right) noexcept {
    return !(left == right);
}

ostream& operator<<(ostream& out_stream, const ResponseCode& response_code) {
    return out_stream << response_code.code() << " " << response_code.reason_phrase();
}

} // namespace http
