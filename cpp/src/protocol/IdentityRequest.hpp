#pragma once

#include <chrono>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

#include "types/Json.hpp"

namespace protocol {

// {"username", "password", "fallback_password", "key_bits", "seconds",
// "minimum_bits"}: a person's identity to make, or a fallback to take over as
// one, which has no "key_bits" (HttpApi §11.3).
// cppcheck-suppress noConstructor
class IdentityRequest {
public:
    using Milliseconds = std::chrono::milliseconds;

    // Both throw std::invalid_argument, saying why but never giving a
    // password, for text that is not such an object in UTF-8, or whose members
    // cannot be used. "minimum_bits" may be left out, for 0.
    [[nodiscard]] static IdentityRequest parse(std::string_view text);
    // Takes a password of any length but none, as the fallback has it already.
    [[nodiscard]] static IdentityRequest parse_takeover(std::string_view text);

    // As it was given: neither normalized nor checked to be one a person may
    // have.
    [[nodiscard]] const std::string& username() const noexcept;
    [[nodiscard]] const std::string& password() const noexcept;
    // Of the fallback made with the identity, or for the one taking over.
    [[nodiscard]] const std::string& fallback_password() const noexcept;
    // At least 2048, whether or not this node makes keys of that size. None for
    // a fallback taking over, whose own key's size it is.
    [[nodiscard]] const std::optional<std::size_t>& key_bits() const noexcept;
    // To search for the nonces of all the drops, together. Neither this nor
    // minimum_bits() is checked against the node's settings.
    [[nodiscard]] Milliseconds search_ms() const noexcept;
    [[nodiscard]] std::size_t minimum_bits() const noexcept;

    // For the log: leaves out the passwords.
    explicit operator std::string() const;

private:
    std::string m_username;
    std::string m_password;
    std::string m_fallback_password;
    std::optional<std::size_t> m_key_bits;
    Milliseconds m_search_ms;
    // Mistaken: cppcheck loses the constructors in files `using` the class.
    // cppcheck-suppress uninitMemberVarNoCtor
    std::size_t m_minimum_bits;

    IdentityRequest(const types::Json& json, std::optional<std::size_t> key_bits);
};

} // namespace protocol
