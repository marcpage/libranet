#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "HeaderNames.hpp"
#include "Headers.hpp"
#include "MediaTypes.hpp"
#include "Url.hpp"
#include "io/MeteredReader.hpp"
#include "types/Converter.hpp"

namespace http {

class Request {
public:
    using Limits = Headers::Limits;

    // A request read() turned down.
    class Refused : public std::invalid_argument {
    public:
        enum class Reason : std::uint8_t {
            LineTooLong,
            HeadersTooLong,
            BodyTooLarge,
            TransferEncoded,
            Unreadable, // Not HTTP
        };

        Refused(Reason reason, const std::string& message, Request request);

        [[nodiscard]] Reason reason() const noexcept;
        // As far as it was read: with no method, unless its line was.
        [[nodiscard]] const Request& request() const noexcept;

    private:
        Reason m_reason;
        std::shared_ptr<const Request> m_request; // Shared, as copying it could throw
    };

    // The next request sent, or nothing if the input ends before the whole of
    // it. Throws Refused.
    [[nodiscard]] static std::optional<Request> read(io::MeteredReader& reader,
                                                     const Limits& limits);

    // A request with a Content-Type only where content_type is not empty.
    [[nodiscard]] static Request make(std::string_view method, std::string target,
                                      std::string body = "", std::string_view content_type = "");

    [[nodiscard]] std::string_view method() const noexcept;
    [[nodiscard]] std::string_view uri() const noexcept;
    // What uri() names, without its query, as sent: not percent-decoded.
    [[nodiscard]] std::string_view path() const;
    // Whether path(), once percent-decoded, is parent, or beneath it, as
    // Url::is_at_or_beneath() tells.
    [[nodiscard]] bool is_at_or_beneath(std::string_view parent) const;
    [[nodiscard]] std::string_view version() const noexcept;
    // The method and target, without the version, as a message names the
    // request.
    [[nodiscard]] std::string request_line() const;

    [[nodiscard]] const Headers& headers() const noexcept;
    Headers& headers() noexcept;
    // The host the Host header names, in lower case, without its port or an
    // IPv6 address's brackets. It is empty when the header names none, as when
    // it is not there, or its brackets are not closed.
    [[nodiscard]] std::string host() const;
    // Whether the Content-Type says the body is JSON, in any case, whatever
    // parameters follow it, such as a charset.
    [[nodiscard]] bool carries_json() const;

    [[nodiscard]] std::string_view body() const noexcept;

    void set_method(std::string new_method);
    void set_uri(std::string new_uri);
    void set_version(std::string new_version);
    void set_body(std::string new_body);

    bool parse_request_line(std::string_view line);
    [[nodiscard]] std::string to_string() const;

    Request() = default;

private:
    std::string m_method;
    std::string m_uri;
    std::string m_version = "HTTP/1.1";
    Headers m_headers;
    std::string m_body;

    [[nodiscard]] bool _read_line(io::MeteredReader& reader);
};

inline Request::Refused::Refused(Reason reason, const std::string& message, Request request)
    : std::invalid_argument(message)
    , m_reason(reason)
    , m_request(std::make_shared<const Request>(std::move(request))) {}

inline Request::Refused::Reason Request::Refused::reason() const noexcept {
    return m_reason;
}

inline const Request& Request::Refused::request() const noexcept {
    return *m_request;
}

inline Request Request::make(std::string_view method, std::string target, std::string body,
                             std::string_view content_type) {
    Request request;

    request.set_method(std::string(method));
    request.set_uri(std::move(target));

    if (!content_type.empty()) {
        request.m_headers.set(content_type_header, content_type);
    }

    request.set_body(std::move(body));
    return request;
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
    return Url::is_at_or_beneath(Url::decode(path(), Url::EncodeContext::UriComponent), parent);
}

inline std::string_view Request::version() const noexcept {
    return m_version;
}

inline std::string Request::request_line() const {
    return m_method + " " + m_uri;
}

inline const Headers& Request::headers() const noexcept {
    return m_headers;
}

inline Headers& Request::headers() noexcept {
    return m_headers;
}

inline std::string Request::host() const {
    const auto authority = types::Converter::lower_case(
        Headers::trim_whitespace(m_headers.get(host_header, "")));

    if (!authority.empty() && '[' == authority.front()) {
        const auto closing = authority.find(']');

        return std::string::npos == closing ? std::string() : authority.substr(1, closing - 1);
    }

    return authority.substr(0, authority.find(':'));
}

inline bool Request::carries_json() const {
    const auto field = m_headers.get(content_type_header, "");
    const auto media_type = types::Converter::trimmed(field.substr(0, field.find(';')));

    return types::Converter::lower_case(media_type) == json_content_type;
}

inline std::string_view Request::body() const noexcept {
    return m_body;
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

inline std::optional<Request> Request::read(io::MeteredReader& reader, const Limits& limits) {
    Request request;
    // Why the request is refused if what is read next is past its limit.
    auto past_limit = Refused::Reason::LineTooLong;

    reader.reset(limits.head_bytes);

    try {
        if (!request._read_line(reader)) {
            return std::nullopt;
        }

        past_limit = Refused::Reason::HeadersTooLong;
        auto headers = Headers::read(reader);

        if (!headers) {
            return std::nullopt;
        }

        request.m_headers = std::move(*headers);
        past_limit = Refused::Reason::BodyTooLarge;
        auto body = Headers::read_body(reader, request.m_headers.body_length(limits.body_bytes));

        if (!body) {
            return std::nullopt;
        }

        request.m_body = std::move(*body);
    } catch (const io::LimitExceeded& error) {
        throw Refused(past_limit, error.what(), request);
    } catch (const Headers::TransferEncoded& error) {
        throw Refused(Refused::Reason::TransferEncoded, error.what(), request);
    } catch (const std::invalid_argument& error) {
        throw Refused(Refused::Reason::Unreadable, error.what(), request);
    }

    return request;
}

// Reads the request's line into it. Returns false if the input ends first.
inline bool Request::_read_line(io::MeteredReader& reader) {
    const auto line = Headers::read_line(reader);

    if (!line) {
        return false;
    }

    if (!parse_request_line(*line)) {
        // Without the line, as it may hold a bundle's key, which is not to be
        // logged.
        throw std::invalid_argument("Not an HTTP request line");
    }

    return true;
}

} // namespace http
