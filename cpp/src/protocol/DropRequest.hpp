#pragma once

#include <chrono>
#include <cstddef>
#include <string>
#include <string_view>
#include <variant>

#include "Credentials.hpp"
#include "storage/Identifier.hpp"

namespace protocol {

// {"target", "text" or "base64", "seconds", "minimum_bits", "encrypt"}:
// content to place at a drop (HttpApi §9.6, §11.6).
// Mistaken: cppcheck loses the constructor in files `using` the class.
// cppcheck-suppress noConstructor
class DropRequest {
public:
    using Content = storage::Identifier::Data;
    using Seconds = std::chrono::duration<double>;
    // None, or for the person of an id, or by a username and password.
    using Encryption = std::variant<std::monostate, storage::Identifier, Credentials>;

    // As many as a SHA-256 hash has.
    static constexpr std::size_t max_minimum_bits = 256;

    // "minimum_bits" and "encrypt" may be left out. Throws
    // std::invalid_argument, saying why but never giving the password, for
    // text that is not such an object in UTF-8, or that the constructor refuses.
    [[nodiscard]] static DropRequest parse(std::string_view text);

    // Throws std::invalid_argument for an empty target, seconds that are
    // negative or not finite, minimum_bits over max_minimum_bits, or a password
    // that RequestPassword::check_new() refuses. What a node's settings allow
    // is for the caller to check.
    DropRequest(std::string target, Content content, Seconds seconds,
                std::size_t minimum_bits = 0, Encryption encryption = {});

    [[nodiscard]] const std::string& target() const noexcept;
    // Before it is encrypted.
    [[nodiscard]] const Content& content() const noexcept;
    [[nodiscard]] Seconds seconds() const noexcept;
    [[nodiscard]] std::size_t minimum_bits() const noexcept;
    // Its username is as Credentials gives it: not checked.
    [[nodiscard]] const Encryption& encryption() const noexcept;

    // For the log: leaves out the content and the password.
    explicit operator std::string() const;

private:
    std::string m_target;
    Content m_content;
    Seconds m_seconds;
    // As above.
    // cppcheck-suppress uninitMemberVarNoCtor
    std::size_t m_minimum_bits;
    Encryption m_encryption;
};

} // namespace protocol
