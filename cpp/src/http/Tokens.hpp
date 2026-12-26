#pragma once

#include <string_view>

namespace http {

// Tokens, as a method, a field's name, and each half of a media type are
// (RFC 9110 §5.6.2).
class Tokens {
public:
    // The characters a token is made of, which RFC 9110 calls tchar.
    static constexpr std::string_view characters = "!#$%&'*+-.^_`|~0123456789"
                                                   "ABCDEFGHIJKLMNOPQRSTUVWXYZ"
                                                   "abcdefghijklmnopqrstuvwxyz";

    // Whether text is a token: one or more of characters, and nothing else.
    [[nodiscard]] static bool is_token(std::string_view text) noexcept;

    Tokens() = delete;
    ~Tokens() = delete;
    Tokens(const Tokens&) = delete;
    Tokens& operator=(const Tokens&) = delete;
    Tokens(Tokens&&) = delete;
    Tokens& operator=(Tokens&&) = delete;
};

inline bool Tokens::is_token(std::string_view text) noexcept {
    return !text.empty() && std::string_view::npos == text.find_first_not_of(characters);
}

} // namespace http
