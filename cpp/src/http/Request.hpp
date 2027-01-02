#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

#include "Headers.hpp"
#include "Version.hpp"
#include "io/MeteredReader.hpp"

namespace http {

class Request {
public:
    using Limits = Headers::Limits;
    using OnHead = std::function<std::size_t(const Request& head)>;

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
    // it. Throws Refused. on_head, if given, is called once its line and
    // headers are read, before its body is, and gives the most bytes its body
    // may have, in place of limits.max_body_bytes.
    [[nodiscard]] static std::optional<Request> read(io::MeteredReader& reader,
                                                     const Limits& limits,
                                                     const OnHead& on_head = {});

    // A request with a Content-Type only where content_type is not empty.
    [[nodiscard]] static Request make(std::string_view method, std::string target,
                                      std::string body = "", std::string_view content_type = "");

    [[nodiscard]] std::string_view method() const noexcept;
    [[nodiscard]] std::string_view uri() const noexcept;
    // What uri() names, without its query, as sent: not percent-decoded.
    [[nodiscard]] std::string_view path() const;
    // What follows prefix in path(), or nothing when it does not start with
    // it.
    [[nodiscard]] std::optional<std::string_view> path_after(std::string_view prefix) const;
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

    bool try_parse_request_line(std::string_view line);
    [[nodiscard]] std::string to_string() const;

    Request() = default;

private:
    std::string m_method;
    std::string m_uri;
    std::string m_version = http_version;
    Headers m_headers;
    std::string m_body;
};

} // namespace http
