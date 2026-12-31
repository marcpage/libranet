#include "Request.hpp"

#include <functional>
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

using http::Headers;
using http::Request;
using io::LimitExceeded;
using io::MeteredReader;
using std::function;
using std::invalid_argument;
using std::make_shared;
using std::nullopt;
using std::optional;
using std::string;
using std::string_view;
using types::Converter;

namespace {

// Reads the request's line into request. Returns false if the input ends first.
bool read_request_line(Request& request, MeteredReader& reader) {
    const auto line = Headers::read_line(reader);

    if (!line) {
        return false;
    }

    if (!request.try_parse_request_line(*line)) {
        // Without the line, as it may hold a bundle's key, which is not to be
        // logged.
        throw invalid_argument("Not an HTTP request line");
    }

    return true;
}

} // namespace

namespace http {

Request::Refused::Refused(Reason reason, const string& message, Request request)
    : invalid_argument(message)
    , m_reason(reason)
    , m_request(make_shared<const Request>(std::move(request))) {}

Request::Refused::Reason Request::Refused::reason() const noexcept {
    return m_reason;
}

const Request& Request::Refused::request() const noexcept {
    return *m_request;
}

optional<Request> Request::read(MeteredReader& reader, const Limits& limits,
                                const function<void()>& on_head) {
    Request request;
    // Why the request is refused if what is read next is past its limit.
    auto past_limit = Refused::Reason::LineTooLong;

    reader.reset(limits.max_head_bytes);

    try {
        if (!read_request_line(request, reader)) {
            return nullopt;
        }

        past_limit = Refused::Reason::HeadersTooLong;
        auto headers = Headers::read(reader);

        if (!headers) {
            return nullopt;
        }

        request.m_headers = std::move(*headers);
        past_limit = Refused::Reason::BodyTooLarge;

        if (on_head) {
            on_head();
        }

        auto body =
            Headers::read_body(reader, request.m_headers.body_length(limits.max_body_bytes));

        if (!body) {
            return nullopt;
        }

        request.m_body = std::move(*body);
    } catch (const LimitExceeded& error) {
        throw Refused(past_limit, error.what(), request);
    } catch (const Headers::TransferEncoded& error) {
        throw Refused(Refused::Reason::TransferEncoded, error.what(), request);
    } catch (const invalid_argument& error) {
        throw Refused(Refused::Reason::Unreadable, error.what(), request);
    }

    return request;
}

Request Request::make(string_view method, string target, string body,
                      string_view content_type) {
    Request request;

    request.set_method(string(method));
    request.set_uri(std::move(target));

    if (!content_type.empty()) {
        request.m_headers.set(content_type_header, content_type);
    }

    request.set_body(std::move(body));
    return request;
}

string_view Request::method() const noexcept {
    return m_method;
}

string_view Request::uri() const noexcept {
    return m_uri;
}

string_view Request::path() const {
    return uri().substr(0, m_uri.find('?'));
}

optional<string_view> Request::path_after(string_view prefix) const {
    const auto whole = path();

    if (whole.substr(0, prefix.size()) != prefix) {
        return nullopt;
    }

    return whole.substr(prefix.size());
}

bool Request::is_at_or_beneath(string_view parent) const {
    return Url::is_at_or_beneath(Url::decode(path(), Url::EncodeContext::UriComponent), parent);
}

string_view Request::version() const noexcept {
    return m_version;
}

string Request::request_line() const {
    return m_method + " " + m_uri;
}

const Headers& Request::headers() const noexcept {
    return m_headers;
}

Headers& Request::headers() noexcept {
    return m_headers;
}

string Request::host() const {
    const auto authority = Converter::lower_case(
        Headers::trim_whitespace(m_headers.get(host_header, "")));

    if (!authority.empty() && '[' == authority.front()) {
        const auto closing = authority.find(']');

        return string::npos == closing ? string() : authority.substr(1, closing - 1);
    }

    return authority.substr(0, authority.find(':'));
}

bool Request::carries_json() const {
    const auto field = m_headers.get(content_type_header, "");
    const auto media_type = Converter::trimmed(field.substr(0, field.find(';')));

    return Converter::lower_case(media_type) == json_content_type;
}

string_view Request::body() const noexcept {
    return m_body;
}

void Request::set_method(string new_method) {
    m_method = std::move(new_method);
}

void Request::set_uri(string new_uri) {
    m_uri = std::move(new_uri);
}

void Request::set_version(string new_version) {
    m_version = std::move(new_version);
}

void Request::set_body(string new_body) {
    m_body = std::move(new_body);
}

bool Request::try_parse_request_line(string_view line) {
    const auto fields = Headers::split_spaces(Headers::trim_whitespace(line), 3);

    if (fields.size() != 3) {
        return false;
    }

    m_method = string(fields.at(0));
    m_uri = string(fields.at(1));
    m_version = string(fields.at(2));
    return true;
}

string Request::to_string() const {
    constexpr auto formatting_overhead_bytes = 64;
    string result;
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

} // namespace http
