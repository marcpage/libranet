#include "RequestPassword.hpp"

#include <cstddef>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

#include "types/Converter.hpp"
#include "types/Json.hpp"
#include "unicode/Nfc.hpp"

using protocol::RequestPassword;
using std::invalid_argument;
using std::nullopt;
using std::optional;
using std::size_t;
using std::string;
using std::string_view;
using types::Converter;
using types::Json;
using unicode::Nfc;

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

void RequestPassword::check_new(string_view password) {
    const auto normalized = Nfc::normalize(password);
    size_t characters = 0;

    for (size_t cursor = 0; cursor < normalized.size(); ++characters) {
        (void)Converter::next_code_point(normalized, cursor);
    }

    if (characters < min_new_characters) {
        throw invalid_argument("A new password must be at least "
                               + std::to_string(min_new_characters) + " characters");
    }
}

} // namespace protocol
