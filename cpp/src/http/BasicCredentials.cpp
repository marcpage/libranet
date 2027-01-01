#include "BasicCredentials.hpp"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "Headers.hpp"
#include "crypto/Base64.hpp"
#include "logger/Logger.hpp"
#include "types/Converter.hpp"

using crypto::Base64;
using std::byte;
using std::invalid_argument;
using std::min;
using std::nullopt;
using std::optional;
using std::string;
using std::string_view;
using std::vector;
using types::Converter;

namespace {

// The text encoded gives in base64, or none when it is not base64.
// Base64::decode() takes some text that is not, such as padding before the
// end, which then reads back as other text.
optional<string> decoded_text(string_view encoded) {
    vector<byte> decoded;

    try {
        decoded = Base64::decode(encoded);
    } catch (const invalid_argument& error) {
        // A character, a length, or padding that base64 does not have.
        lDebug << "Ignoring credentials that are not base64:" << error.what();
        return nullopt;
    }

    if (Base64::encode(decoded) != encoded) {
        return nullopt;
    }

    return Converter::text_of(decoded);
}

// user_pass, once it is known to join a username and password in UTF-8.
// Throws std::invalid_argument for one that does not.
string_view checked(string_view user_pass) {
    if (string_view::npos == user_pass.find(':')) {
        throw invalid_argument("Basic credentials join a username and password with a ':'");
    }

    if (!Converter::is_utf8(user_pass)) {
        throw invalid_argument("Basic credentials must be text in UTF-8");
    }

    return user_pass;
}

} // namespace

namespace http {

// A field that cannot be read gives none, so that it never stands for
// credentials that were not sent.
optional<BasicCredentials> BasicCredentials::try_parse(string_view text) {
    const auto space = min(text.find(' '), text.size());

    if (!Converter::equal_ignoring_case(text.substr(0, space), basic_scheme)) {
        return nullopt;
    }

    const auto user_pass = decoded_text(Headers::trim_whitespace(text.substr(space)));

    if (!user_pass) {
        return nullopt;
    }

    try {
        return BasicCredentials(*user_pass);
    } catch (const invalid_argument& error) {
        // No ':', or not UTF-8.
        lDebug << "Ignoring credentials that cannot be read:" << error.what();
        return nullopt;
    }
}

BasicCredentials::BasicCredentials(string_view user_pass)
    : m_username(checked(user_pass).substr(0, user_pass.find(':')))
    , m_password(user_pass.substr(m_username.size() + 1)) {}

// The password is wiped from memory once it is no longer needed, with all the
// room it had, where a password moved out of it leaves bytes behind.
BasicCredentials::~BasicCredentials() {
    m_password.resize(m_password.capacity());

    // Stored through a volatile, which the compiler cannot leave out as a
    // store that is never read, as it could with std::fill().
    for (volatile char& character : m_password) {
        // cppcheck-suppress useStlAlgorithm
        character = '\0';
    }
}

const string& BasicCredentials::username() const noexcept {
    return m_username;
}

const string& BasicCredentials::password() const noexcept {
    return m_password;
}

string BasicCredentials::user_pass() const {
    return m_username + ":" + m_password;
}

string BasicCredentials::to_string() const {
    return string(basic_scheme) + " " + Base64::encode(user_pass());
}

} // namespace http
