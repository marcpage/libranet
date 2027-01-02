#include "Credentials.hpp"

#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "types/Json.hpp"

using protocol::Credentials;
using std::invalid_argument;
using std::string;
using std::string_view;
using types::Json;

namespace protocol {

Credentials Credentials::parse(string_view text) {
    return from_json(Json::parse_utf8(text, "Credentials"));
}

Credentials Credentials::from_json(const Json& json) {
    const auto* const username = json.find("username");
    const auto* const password = json.find("password");

    if (nullptr == username || !username->is_string() || nullptr == password
        || !password->is_string()) {
        throw invalid_argument("Credentials must be a JSON object whose \"username\" and "
                               "\"password\" are strings");
    }

    return Credentials(username->string(), password->string());
}

Credentials::Credentials(string username, string password)
    : m_username(std::move(username))
    , m_password(std::move(password)) {
    if (m_password.empty()) {
        throw invalid_argument("A password must not be empty");
    }
}

const string& Credentials::username() const noexcept {
    return m_username;
}

const string& Credentials::password() const noexcept {
    return m_password;
}

Credentials::operator string() const {
    return "credentials of " + m_username;
}

} // namespace protocol
