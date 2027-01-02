#pragma once

#include <chrono>
#include <cstddef>
#include <string>
#include <string_view>
#include <variant>

#include "Credentials.hpp"
#include "storage/Identifier.hpp"
#include "types/SharedSettings.hpp"

namespace protocol {

// {"target", "text" or "base64", "seconds", "minimum_bits", "encrypt"}:
// content to place at a drop (HttpApi §9.6, §11.6).
// Mistaken: cppcheck loses the constructor in files `using` the class.
// cppcheck-suppress noConstructor
class DropRequest {
public:
    using Content = storage::Identifier::Data;
    using Milliseconds = std::chrono::milliseconds;
    // None, or for the person of an id, or by a username and password.
    using Encryption = std::variant<std::monostate, storage::Identifier, Credentials>;

    static constexpr Milliseconds max_search_ms = types::longest_duration;
    // As many as a SHA-256 hash has.
    static constexpr std::size_t max_minimum_bits = 256;

    // "minimum_bits" and "encrypt" may be left out. Throws
    // std::invalid_argument, saying why but never giving the password, for
    // text that is not such an object in UTF-8, or that the constructor refuses.
    [[nodiscard]] static DropRequest parse(std::string_view text);

    // Throws std::invalid_argument for an empty target, a search_ms that is
    // negative or over max_search_ms, minimum_bits over max_minimum_bits, or a
    // password that RequestPassword::check_new() refuses. What a node's
    // settings allow is for the caller to check.
    DropRequest(std::string target, Content content, Milliseconds search_ms,
                std::size_t minimum_bits = 0, Encryption encryption = {});

    [[nodiscard]] const std::string& target() const noexcept;
    // Before it is encrypted.
    [[nodiscard]] const Content& content() const noexcept;
    [[nodiscard]] Milliseconds search_ms() const noexcept;
    [[nodiscard]] std::size_t minimum_bits() const noexcept;
    // Its username is as Credentials gives it: not checked.
    [[nodiscard]] const Encryption& encryption() const noexcept;

    // For the log: leaves out the content and the password.
    explicit operator std::string() const;

private:
    std::string m_target;
    Content m_content;
    Milliseconds m_search_ms;
    // As above.
    // cppcheck-suppress uninitMemberVarNoCtor
    std::size_t m_minimum_bits;
    Encryption m_encryption;
};

} // namespace protocol
