#pragma once

#include <string>
#include <string_view>

#include "types/Json.hpp"

namespace protocol {

// {"username": "<username>", "password": "<password>"}: what a person signs in
// with, or opens a block with (HttpApi §11.4, §11.6).
class Credentials {
public:
    // Throws std::invalid_argument, saying why but never giving the password,
    // for text that is not such an object in UTF-8, or an empty password.
    [[nodiscard]] static Credentials parse(std::string_view text);
    // As parse() does.
    [[nodiscard]] static Credentials from_json(const types::Json& json);

    // Throws std::invalid_argument for an empty password.
    Credentials(std::string username, std::string password);

    // As it was given: neither normalized nor checked to be one a person may have.
    [[nodiscard]] const std::string& username() const noexcept;
    [[nodiscard]] const std::string& password() const noexcept;

    // For the log: leaves out the password.
    explicit operator std::string() const;

private:
    std::string m_username;
    std::string m_password;
};

} // namespace protocol
