#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

#include "types/Json.hpp"

namespace protocol {

// The password of a bundle that a request names or makes, if it has one.
class RequestPassword {
public:
    static constexpr std::size_t min_new_characters = 8;

    // None when "password" is left out or null. Throws std::invalid_argument,
    // naming request as what, as "A build", for one that is not a string.
    [[nodiscard]] static std::optional<std::string> password_in(const types::Json& request,
                                                                const std::string& what);
    // Gives back password. Throws std::invalid_argument for an empty one.
    [[nodiscard]] static std::optional<std::string>
    not_empty(std::optional<std::string> password);

    // Throws std::invalid_argument, never giving password, for one too short to
    // protect something new (HttpApi §11.3), measured in NFC, or not UTF-8.
    static void check_new(std::string_view password);

    RequestPassword() = delete;
    ~RequestPassword() = delete;
    RequestPassword(const RequestPassword&) = delete;
    RequestPassword& operator=(const RequestPassword&) = delete;
    RequestPassword(RequestPassword&&) = delete;
    RequestPassword& operator=(RequestPassword&&) = delete;
};

} // namespace protocol
