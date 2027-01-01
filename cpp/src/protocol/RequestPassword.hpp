#pragma once

#include <optional>
#include <string>

#include "types/Json.hpp"

namespace protocol {

// The password of a bundle that a request names or makes, if it has one.
class RequestPassword {
public:
    // What request gives as "password", or none when that is left out or null.
    // Throws std::invalid_argument, naming request as what, as "A build", for
    // one that is not a string.
    [[nodiscard]] static std::optional<std::string> password_in(const types::Json& request,
                                                                const std::string& what);
    // password itself. Throws std::invalid_argument for an empty one.
    [[nodiscard]] static std::optional<std::string>
    not_empty(std::optional<std::string> password);

    RequestPassword() = delete;
    ~RequestPassword() = delete;
    RequestPassword(const RequestPassword&) = delete;
    RequestPassword& operator=(const RequestPassword&) = delete;
    RequestPassword(RequestPassword&&) = delete;
    RequestPassword& operator=(RequestPassword&&) = delete;
};

} // namespace protocol
