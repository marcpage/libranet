#include "RequestPassword.hpp"

#include <optional>
#include <stdexcept>
#include <string>

#include "types/Json.hpp"

using protocol::RequestPassword;
using std::invalid_argument;
using std::nullopt;
using std::optional;
using std::string;
using types::Json;

namespace protocol {

optional<string> RequestPassword::password_in(const Json& request, const string& what) {
    const auto* const password = request.find("password");

    if (nullptr == password || password->is_null()) {
        return nullopt;
    }

    if (!password->is_string()) {
        throw invalid_argument(what + "'s \"password\" must be a string");
    }

    return password->string();
}

optional<string> RequestPassword::not_empty(optional<string> password) {
    if (password && password->empty()) {
        throw invalid_argument("A password must not be empty; leave it out for none");
    }

    return password;
}

} // namespace protocol
