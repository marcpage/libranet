#pragma once

#include <cstdint>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>

namespace http {

class ResponseCode {
public:
    enum class Status : std::uint16_t {
        // 1xx Informational
        Continue = 100,
        SwitchingProtocols = 101,
        Processing = 102,
        EarlyHints = 103,

        // 2xx Success
        Ok = 200,
        Created = 201,
        Accepted = 202,
        NonAuthoritativeInformation = 203,
        NoContent = 204,
        ResetContent = 205,
        PartialContent = 206,
        MultiStatus = 207,

        // 3xx Redirection
        MultipleChoices = 300,
        MovedPermanently = 301,
        Found = 302,
        SeeOther = 303,
        NotModified = 304,
        UseProxy = 305,
        TemporaryRedirect = 307,
        PermanentRedirect = 308,

        // 4xx Client Errors
        BadRequest = 400,
        Unauthorized = 401,
        PaymentRequired = 402,
        Forbidden = 403,
        NotFound = 404,
        MethodNotAllowed = 405,
        NotAcceptable = 406,
        ProxyAuthenticationRequired = 407,
        RequestTimeout = 408,
        Conflict = 409,
        Gone = 410,
        LengthRequired = 411,
        PreconditionFailed = 412,
        PayloadTooLarge = 413,
        UriTooLong = 414,
        UnsupportedMediaType = 415,
        RangeNotSatisfiable = 416,
        ExpectationFailed = 417,
        ImATeapot = 418,
        UnprocessableEntity = 422,
        TooManyRequests = 429,
        RequestHeaderFieldsTooLarge = 431,

        // 5xx Server Errors
        InternalServerError = 500,
        NotImplemented = 501,
        BadGateway = 502,
        ServiceUnavailable = 503,
        GatewayTimeout = 504,
        HttpVersionNotSupported = 505,
        VariantAlsoNegotiates = 506,
        InsufficientStorage = 507,
        LoopDetected = 508,
        NotExtended = 510,
        NetworkAuthenticationRequired = 511,
    };

    // Implicit, so that a Status may stand for a ResponseCode.
    // cppcheck-suppress noExplicitConstructor
    // NOLINTNEXTLINE(*-explicit-constructor)
    ResponseCode(Status status, std::optional<std::string> custom_reason = std::nullopt);

    explicit ResponseCode(std::uint16_t code,
                          std::optional<std::string> custom_reason = std::nullopt);

    [[nodiscard]] Status status() const noexcept;
    [[nodiscard]] std::uint16_t code() const noexcept;
    [[nodiscard]] std::string_view reason_phrase() const noexcept;

    [[nodiscard]] bool is_informational() const noexcept; // 1xx
    [[nodiscard]] bool is_success() const noexcept;       // 2xx
    [[nodiscard]] bool is_redirection() const noexcept;   // 3xx
    [[nodiscard]] bool is_client_error() const noexcept;  // 4xx
    [[nodiscard]] bool is_server_error() const noexcept;  // 5xx
    [[nodiscard]] bool is_error() const noexcept;         // 4xx or 5xx
    // Whether an answer with it has no body (RFC 9110 §6.4.1).
    [[nodiscard]] bool is_bodiless() const noexcept;

    [[nodiscard]] static std::string_view default_reason_phrase(Status status) noexcept;
    [[nodiscard]] static std::string_view default_reason_phrase(std::uint16_t code) noexcept;

    friend bool operator==(const ResponseCode& left, const ResponseCode& right) noexcept;
    friend bool operator!=(const ResponseCode& left, const ResponseCode& right) noexcept;
    friend bool operator==(const ResponseCode& left, Status right) noexcept;
    friend bool operator!=(const ResponseCode& left, Status right) noexcept;

    friend std::ostream& operator<<(std::ostream& out_stream, const ResponseCode& response_code);

    ResponseCode() = default;

private:
    // Each class of codes runs up to the start of the next.
    static constexpr std::uint16_t informational_start = 100;
    static constexpr std::uint16_t success_start = 200;
    static constexpr std::uint16_t redirection_start = 300;
    static constexpr std::uint16_t client_error_start = 400;
    static constexpr std::uint16_t server_error_start = 500;
    static constexpr std::uint16_t server_error_end = 600;

    Status m_status = Status::Ok;
    std::optional<std::string> m_custom_reason;
};

} // namespace http
