#pragma once

#include <cctype>
#include <cstdint>
#include <initializer_list>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "Query.hpp"

namespace http {

class Url {
public:
    enum class EncodeContext : std::uint8_t {
        UriComponent, // RFC 3986: unreserved chars, spaces -> %20
        FormUrl,      // Query/Form: unreserved chars, spaces -> +
    };

    // RFC 3986 §2.3, besides letters and digits.
    static constexpr std::string_view unreserved = "-_.~";

    [[nodiscard]] static std::optional<Url> parse(std::string_view url_string);

    [[nodiscard]] static std::string encode(std::string_view value,
                                            EncodeContext context = EncodeContext::FormUrl);
    [[nodiscard]] static std::string encode(std::string_view value,
                                            std::string_view allowed_characters,
                                            bool space_to_plus);

    [[nodiscard]] static std::string decode(std::string_view value,
                                            EncodeContext context = EncodeContext::FormUrl);
    [[nodiscard]] static std::string decode(std::string_view value, bool plus_to_space);

    // Whether path, without a query, is parent, or beneath it: /data/x is
    // beneath /data, but /database is not. A parent that ends in a slash, such
    // as /, has every path that starts with it.
    [[nodiscard]] static bool is_at_or_beneath(std::string_view path, std::string_view parent);

    [[nodiscard]] std::string_view scheme() const noexcept;
    [[nodiscard]] std::string username() const;
    [[nodiscard]] std::string password() const;
    [[nodiscard]] std::string_view host() const noexcept;
    [[nodiscard]] std::optional<std::uint16_t> port() const noexcept;
    [[nodiscard]] std::optional<std::uint16_t> effective_port() const;
    // As to_string() writes them, but with the port the scheme implies where
    // none is given.
    [[nodiscard]] std::string host_and_port() const;
    [[nodiscard]] std::string path() const;
    [[nodiscard]] std::string fragment() const;

    [[nodiscard]] const Query& query() const noexcept;
    Query& query() noexcept;
    [[nodiscard]] std::optional<std::string> query(std::string_view key) const;
    void set_query(std::string_view key, std::string_view value);
    [[nodiscard]] bool has_query(std::string_view key) const noexcept;
    void remove_query(std::string_view key);
    void set_query_parameters(
        std::initializer_list<std::pair<std::string_view, std::string_view>> parameters);

    void set_scheme(std::string new_scheme);
    void set_username(std::string_view new_username);
    void set_password(std::string_view new_password);
    void set_host(std::string new_host);
    void set_port(std::uint16_t new_port);
    void set_path(std::string_view new_path);
    void set_query(Query new_query);
    void set_fragment(std::string_view new_fragment);

    void append(std::string_view relative_url);

    [[nodiscard]] std::string to_string() const;

    friend bool operator==(const Url& left, const Url& right);
    friend bool operator!=(const Url& left, const Url& right);
    friend bool operator<(const Url& left, const Url& right);

    friend std::istream& operator>>(std::istream& in_stream, Url& url);
    friend std::ostream& operator<<(std::ostream& out_stream, const Url& url);

    Url() = default;

private:
    // The characters a username or password keeps unencoded (RFC 3986
    // §3.2.1), and that the setters do not write a space as '+', as only a
    // form does.
    static constexpr std::string_view userinfo_allowed = "-_.~!$&'()*+,;=";
    static constexpr bool not_space_to_plus = false;

    std::string m_scheme;
    std::string m_username;
    std::string m_password;
    std::string m_host;
    std::optional<std::uint16_t> m_port;
    std::string m_path = "/";
    Query m_query;
    std::string m_fragment;

    // Each gives its part of url_string, and takes it off, or gives an empty
    // one when url_string has none.
    [[nodiscard]] static std::string _take_fragment(std::string_view& url_string);
    [[nodiscard]] static Query _take_query(std::string_view& url_string);
    [[nodiscard]] static std::string _take_scheme(std::string_view& url_string);
    [[nodiscard]] bool _read_authority(std::string_view authority);
    void _append_path(std::string_view relative_path);
    [[nodiscard]] static std::optional<std::uint16_t> _parse_port(std::string_view text);
    [[nodiscard]] std::string _written_host() const;
    [[nodiscard]] static bool _is_hex_digit(char character) noexcept;
};

} // namespace http
