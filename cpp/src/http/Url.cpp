#include "Url.hpp"

#include <cctype>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <iomanip>
#include <iostream>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "Query.hpp"
#include "logger/Logger.hpp"
#include "types/Converter.hpp"

using http::Query;
using std::hex;
using std::initializer_list;
using std::invalid_argument;
using std::ios_base;
using std::isalnum;
using std::istream;
using std::isxdigit;
using std::nullopt;
using std::optional;
using std::ostream;
using std::ostringstream;
using std::out_of_range;
using std::pair;
using std::setw;
using std::size_t;
using std::stoi;
using std::string;
using std::string_view;
using std::uint16_t;
using std::uppercase;

namespace {

// std::isxdigit takes an unsigned char's value.
bool is_hex_digit(char character) noexcept {
    return isxdigit(static_cast<unsigned char>(character)) != 0;
}

// Each of the next three gives its part of url_string, and takes it off, or
// gives an empty one when url_string has none.
string take_fragment(string_view& url_string) {
    const auto fragment_position = url_string.find('#');

    if (string_view::npos == fragment_position) {
        return {};
    }

    string fragment(url_string.substr(fragment_position + 1));

    url_string = url_string.substr(0, fragment_position);
    return fragment;
}

Query take_query(string_view& url_string) {
    const auto query_position = url_string.find('?');

    if (string_view::npos == query_position) {
        return {};
    }

    // With its '?', which Query::parse drops, so that a query that itself
    // starts with '?' keeps it.
    auto query = Query::parse(url_string.substr(query_position));

    url_string = url_string.substr(0, query_position);
    return query;
}

string take_scheme(string_view& url_string) {
    const auto scheme_end = url_string.find("://");

    // A "://" after the first '/' is in the path, and names no scheme.
    if (string_view::npos == scheme_end || scheme_end > url_string.find('/')) {
        return {};
    }

    string scheme(url_string.substr(0, scheme_end));

    url_string.remove_prefix(scheme_end + 3);
    return scheme;
}

optional<uint16_t> parse_port(string_view text) {
    try {
        return types::Converter::parse_decimal<uint16_t>(text);
    } catch (const invalid_argument& error) {
        lDebug << "Could not read a URL's port:" << error.what();
        return nullopt; // not a number
    } catch (const out_of_range& error) {
        lDebug << "Could not read a URL's port:" << error.what();
        return nullopt; // too large for a port
    }
}

// The host, with an IPv6 address in brackets.
string written_host(const string& host) {
    const bool is_ipv6 = (host.find(':') != string::npos);

    if (is_ipv6 && (host.front() != '[' || host.back() != ']')) {
        return "[" + host + "]";
    }

    return host;
}

// Where relative_path leads from path: a path that starts with '/' replaces
// path entirely, and any other is resolved against path's directory.
string resolved_path(string path, string_view relative_path) {
    if ('/' == relative_path.front()) {
        return string(relative_path);
    }

    const auto last_slash = path.rfind('/');

    if (last_slash != string::npos) {
        path.erase(last_slash + 1); // Retain up to and including the last slash
    } else {
        path = "/";
    }

    path += relative_path;
    return path;
}

} // namespace

namespace http {

optional<Url> Url::try_parse(string_view url_string) {
    if (url_string.empty()) {
        return nullopt;
    }

    Url url;

    url.m_fragment = take_fragment(url_string);
    url.m_query = take_query(url_string);
    url.m_scheme = take_scheme(url_string);

    // Separate Authority from Path
    const auto path_start = url_string.find('/');

    string_view authority;

    if (path_start != string_view::npos) {
        authority = url_string.substr(0, path_start);
        url.m_path = string(url_string.substr(path_start));
    } else {
        authority = url_string;
        url.m_path = "/";
    }

    if (!url._read_authority(authority)) {
        return nullopt;
    }

    // Only the brackets around an IPv6 address: in a host they would be
    // written as if they were those.
    if (url.m_host.find_first_of("[]") != string::npos) {
        return nullopt;
    }

    return url;
}

string Url::encode(string_view value, EncodeContext context) {
    return encode(value, unreserved, context);
}

string Url::encode(string_view value, string_view allowed_characters,
                   EncodeContext context) {
    ostringstream escaped;

    // fill() returns the old fill character, which is not needed.
    (void)escaped.fill('0');
    escaped << hex;

    for (const auto character : value) {
        // Bytes above 0x7F are negative in a signed char, so they go through
        // unsigned char before std::isalnum and before printing as hex.
        const auto byte = static_cast<unsigned char>(character);

        if (' ' == character) {
            if (EncodeContext::FormUrl == context) {
                escaped << '+';
            } else {
                escaped << "%20";
            }
        } else if (isalnum(byte) != 0
                   || allowed_characters.find(character) != string_view::npos) {
            // Keep character as-is if it's alphanumeric or explicitly allowed
            escaped << character;
        } else {
            escaped << '%' << uppercase
                    << setw(2) << static_cast<int>(byte);
        }
    }

    return escaped.str();
}

string Url::decode(string_view value, EncodeContext context) {
    const bool plus_to_space = (EncodeContext::FormUrl == context);
    string decoded;
    decoded.reserve(value.size());

    size_t character_index = 0;

    while (character_index < value.size()) {
        if (plus_to_space && '+' == value.at(character_index)) {
            decoded += ' ';
            ++character_index;
        } else if ('%' == value.at(character_index) && character_index + 2 < value.size()
                   && is_hex_digit(value.at(character_index + 1))
                   && is_hex_digit(value.at(character_index + 2))) {
            constexpr int hex_base = 16;
            const string escaped_byte(value.substr(character_index + 1, 2));

            decoded += static_cast<char>(stoi(escaped_byte, nullptr, hex_base));
            character_index += 3;
        } else {
            decoded += value.at(character_index);
            ++character_index;
        }
    }

    return decoded;
}

bool Url::is_at_or_beneath(string_view path, string_view parent) {
    if (path.substr(0, parent.size()) != parent) {
        return false;
    }

    return path.size() == parent.size() || (!parent.empty() && '/' == parent.back())
           || '/' == path.at(parent.size());
}

string_view Url::scheme() const noexcept {
    return m_scheme;
}

string Url::username() const {
    return decode(m_username, EncodeContext::UriComponent);
}

string Url::password() const {
    return decode(m_password, EncodeContext::UriComponent);
}

string_view Url::host() const noexcept {
    return m_host;
}

optional<uint16_t> Url::port() const noexcept {
    return m_port;
}

optional<uint16_t> Url::effective_port() const {
    const auto explicit_port = port();

    if (explicit_port.has_value()) {
        return explicit_port;
    }

    constexpr uint16_t https_port = 443;
    constexpr uint16_t ftp_port = 21;
    const string lower_scheme = types::Converter::lower_case(m_scheme);

    if (http_scheme == lower_scheme || "ws" == lower_scheme) {
        return http_port;
    }

    if (https_scheme == lower_scheme || "wss" == lower_scheme) {
        return https_port;
    }

    if ("ftp" == lower_scheme) {
        return ftp_port;
    }

    return nullopt; // Unknown or empty scheme/port
}

bool Url::is_dialable() const {
    return types::Converter::equal_ignoring_case(http_scheme, m_scheme) && !m_host.empty();
}

string Url::host_and_port() const {
    const auto shown_port = effective_port();

    return written_host(m_host) + (shown_port ? ":" + std::to_string(*shown_port) : "");
}

string Url::path() const {
    return decode(m_path, EncodeContext::UriComponent);
}

string Url::fragment() const {
    return decode(m_fragment, EncodeContext::UriComponent);
}

const Query& Url::query() const noexcept {
    return m_query;
}

Query& Url::query() noexcept {
    return m_query;
}

optional<string> Url::query(string_view key) const {
    const auto value = m_query.first(key);

    if (!value.has_value()) {
        return nullopt;
    }

    return decode(value.value(), EncodeContext::FormUrl);
}

void Url::set_query(string_view key, string_view value) {
    const string encoded_key = encode(key, EncodeContext::FormUrl);
    const string encoded_value = encode(value, EncodeContext::FormUrl);

    m_query.set(encoded_key, encoded_value);
}

bool Url::has_query(string_view key) const noexcept {
    const string encoded_key = encode(key, EncodeContext::FormUrl);
    return m_query.first(encoded_key).has_value();
}

void Url::remove_query(string_view key) {
    const string encoded_key = encode(key, EncodeContext::FormUrl);
    m_query.remove(encoded_key);
}

void Url::set_query_parameters(
    initializer_list<pair<string_view, string_view>> parameters) {
    for (const auto& [key, value] : parameters) {
        set_query(key, value);
    }
}

void Url::set_scheme(string new_scheme) {
    m_scheme = std::move(new_scheme);
}

void Url::set_username(string_view new_username) {
    m_username = encode(new_username, userinfo_allowed, EncodeContext::UriComponent);
}

void Url::set_password(string_view new_password) {
    m_password = encode(new_password, userinfo_allowed, EncodeContext::UriComponent);
}

void Url::set_host(string new_host) {
    if (new_host.size() >= 2 && '[' == new_host.front() && ']' == new_host.back()) {
        new_host.erase(0, 1);
        new_host.pop_back();
    }

    m_host = std::move(new_host);
}

void Url::set_port(uint16_t new_port) {
    m_port = new_port;
}

void Url::set_path(string_view new_path) {
    constexpr string_view unreserved_and_slash = "-_.~/";

    m_path = encode(new_path, unreserved_and_slash, EncodeContext::UriComponent);
}

void Url::set_query(Query new_query) {
    m_query = std::move(new_query);
}

void Url::set_fragment(string_view new_fragment) {
    constexpr string_view fragment_allowed = "-_.~!$&'()*+,;=/?";

    m_fragment = encode(new_fragment, fragment_allowed, EncodeContext::UriComponent);
}

void Url::append(string_view relative_url) {
    if (relative_url.empty()) {
        return;
    }

    // 1. If it's an absolute URL (contains a scheme), parse and replace
    // entirely
    if (relative_url.find("://") != string_view::npos) {
        auto absolute_url = Url::try_parse(relative_url);

        if (absolute_url.has_value()) {
            *this = std::move(absolute_url.value());
        }

        return;
    }

    // 2. Extract fragment if present in the relative reference
    auto relative_fragment = take_fragment(relative_url);

    if (!relative_fragment.empty()) {
        m_fragment = std::move(relative_fragment);
    }

    // 3. Extract query if present in the relative reference
    auto relative_query = take_query(relative_url);

    if (!relative_query.empty()) {
        m_query = std::move(relative_query);
    }

    // 4. What is left is the path
    if (!relative_url.empty()) {
        m_path = resolved_path(m_path, relative_url);
    }
}

string Url::to_string() const {
    string result;

    if (!m_scheme.empty()) {
        result += m_scheme;
        result += "://";
    }

    if (!m_username.empty() || !m_password.empty()) {
        result += m_username;

        if (!m_password.empty()) {
            result += ":" + m_password;
        }

        result += '@';
    }

    result += written_host(m_host);

    if (m_port.has_value()) {
        result += ':';
        result += std::to_string(m_port.value());
    }

    result += m_path;

    if (!m_query.empty()) {
        result += '?';
        result += m_query.to_string();
    }

    if (!m_fragment.empty()) {
        result += '#';
        result += m_fragment;
    }

    return result;
}

bool operator==(const Url& left, const Url& right) {
    using types::Converter;

    return Converter::equal_ignoring_case(left.m_scheme, right.m_scheme)
           && left.m_username == right.m_username
           && left.m_password == right.m_password
           && Converter::equal_ignoring_case(left.m_host, right.m_host)
           && left.m_port == right.m_port
           && left.m_path == right.m_path
           && left.m_query.to_string() == right.m_query.to_string()
           && left.m_fragment == right.m_fragment;
}

bool operator!=(const Url& left, const Url& right) {
    return !(left == right);
}

bool operator<(const Url& left, const Url& right) {
    const auto left_scheme = types::Converter::lower_case(left.m_scheme);
    const auto right_scheme = types::Converter::lower_case(right.m_scheme);

    if (left_scheme != right_scheme) {
        return left_scheme < right_scheme;
    }

    if (left.m_username != right.m_username) {
        return left.m_username < right.m_username;
    }

    if (left.m_password != right.m_password) {
        return left.m_password < right.m_password;
    }

    const auto left_host = types::Converter::lower_case(left.m_host);
    const auto right_host = types::Converter::lower_case(right.m_host);

    if (left_host != right_host) {
        return left_host < right_host;
    }

    if (left.m_port != right.m_port) {
        return left.m_port < right.m_port;
    }

    if (left.m_path != right.m_path) {
        return left.m_path < right.m_path;
    }

    const auto left_query = left.m_query.to_string();
    const auto right_query = right.m_query.to_string();

    if (left_query != right_query) {
        return left_query < right_query;
    }

    return left.m_fragment < right.m_fragment;
}

istream& operator>>(istream& in_stream, Url& url) {
    string url_text;

    if (!(in_stream >> url_text)) {
        return in_stream;
    }

    const auto parsed_url = Url::try_parse(url_text);

    if (!parsed_url.has_value()) {
        in_stream.setstate(ios_base::failbit);
        return in_stream;
    }

    url = parsed_url.value();

    return in_stream;
}

ostream& operator<<(ostream& out_stream, const Url& url) {
    out_stream << url.to_string();
    return out_stream;
}

// Reads the username, password, host, and port. Returns false for a port that
// is not one. An empty one is none (RFC 3986 §3.2.3).
bool Url::_read_authority(string_view authority) {
    if (authority.empty()) {
        return true;
    }

    const auto at_position = authority.rfind('@');

    if (at_position != string_view::npos) {
        const auto user_info = authority.substr(0, at_position);
        const auto colon_position = user_info.find(':');

        if (colon_position != string_view::npos) {
            m_username = string(user_info.substr(0, colon_position));
            m_password = string(user_info.substr(colon_position + 1));
        } else {
            m_username = string(user_info);
        }

        authority.remove_prefix(at_position + 1);
    }

    const auto colon_position = authority.rfind(':');

    if (colon_position != string_view::npos) {
        const auto closing_bracket = authority.rfind(']');

        if (string_view::npos == closing_bracket || colon_position > closing_bracket) {
            const auto port_text = authority.substr(colon_position + 1);

            m_port = parse_port(port_text);

            if (!m_port && !port_text.empty()) {
                return false;
            }

            authority = authority.substr(0, colon_position);
        }
    }

    if (authority.size() >= 2 && '[' == authority.front() && ']' == authority.back()) {
        authority.remove_prefix(1);
        authority.remove_suffix(1);
    }

    m_host = string(authority);
    return true;
}

} // namespace http
