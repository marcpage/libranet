#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace http {

// The username and password of the Basic scheme (RFC 7617 §2), in UTF-8. The
// password is wiped from memory as it goes.
class BasicCredentials {
public:
    // The credentials an Authorization field's value gives, whatever the case
    // of its scheme, or none when it names another scheme, or what it gives
    // is not base64, not UTF-8, or holds no ':'.
    [[nodiscard]] static std::optional<BasicCredentials> parse(std::string_view text);

    // Throws std::invalid_argument for user_pass with no ':', or not in UTF-8.
    explicit BasicCredentials(std::string_view user_pass);
    ~BasicCredentials();

    // Up to the first ':', which a username cannot hold (RFC 7617 §2).
    [[nodiscard]] const std::string& username() const noexcept;
    [[nodiscard]] const std::string& password() const noexcept;
    [[nodiscard]] std::string user_pass() const;
    // As an Authorization field's value.
    [[nodiscard]] std::string to_string() const;

    BasicCredentials(BasicCredentials&&) noexcept = default;
    BasicCredentials& operator=(BasicCredentials&&) noexcept = default;

    BasicCredentials(const BasicCredentials&) = delete;
    BasicCredentials& operator=(const BasicCredentials&) = delete;

private:
    // As RFC 7617 §2 writes it; it is read whatever its case (RFC 9110
    // §11.1).
    static constexpr std::string_view basic_scheme = "Basic";

    std::string m_username;
    std::string m_password;

    [[nodiscard]] static std::optional<std::string> _decode(std::string_view encoded);
    [[nodiscard]] static std::string_view _checked(std::string_view user_pass);
};

} // namespace http
