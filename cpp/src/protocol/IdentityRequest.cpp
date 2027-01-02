#include "IdentityRequest.hpp"

#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

#include "types/Converter.hpp"
#include "types/Json.hpp"
#include "types/SharedSettings.hpp"
#include "unicode/Nfc.hpp"

using protocol::IdentityRequest;
using std::int64_t;
using std::invalid_argument;
using std::llround;
using std::nullopt;
using std::optional;
using std::size_t;
using std::string;
using std::string_view;
using std::to_string;
using std::chrono::duration;
using types::Converter;
using types::Json;
using types::longest_duration;
using unicode::Nfc;

namespace {

using Milliseconds = IdentityRequest::Milliseconds;

constexpr auto password_member = "password";
constexpr auto fallback_password_member = "fallback_password";

// Of a new password, once normalized (HttpApi §11.3).
constexpr size_t min_password_characters = 8;
constexpr int64_t min_key_bits = 2'048;
// As many as a SHA-256 hash has.
constexpr int64_t max_minimum_bits = 256;

// An error names the member, and never gives what it holds.
invalid_argument refusal(string_view member, string_view reason) {
    return invalid_argument("\"" + string(member) + "\" must " + string(reason));
}

// Throws invalid_argument, naming it as what, for text that is not a JSON
// object in UTF-8.
Json object_in(string_view text, const string& what) {
    auto json = Json::parse_utf8(text, what);

    if (!json.is_object()) {
        throw invalid_argument(what + " must be a JSON object");
    }

    return json;
}

string text_of(const Json& json, string_view member) {
    const auto* const value = json.find(member);

    if (nullptr == value || !value->is_string()) {
        throw refusal(member, "be a string");
    }

    return value->string();
}

size_t key_bits_of(const Json& json) {
    const auto* const key_bits = json.find("key_bits");

    if (nullptr == key_bits || !key_bits->is_integer() || key_bits->integer() < min_key_bits) {
        throw refusal("key_bits", "be a whole number, at least " + to_string(min_key_bits));
    }

    return static_cast<size_t>(key_bits->integer());
}

// To the nearest millisecond.
Milliseconds search_time_of(const Json& json) {
    const auto* const seconds = json.find("seconds");

    if (nullptr == seconds || !seconds->is_number() || seconds->real() < 0
        || seconds->real() > duration<double>(longest_duration).count()) {
        throw refusal("seconds", "be a number from 0 to " + to_string(longest_duration.count()));
    }

    const duration<double, Milliseconds::period> search_ms = duration<double>(seconds->real());

    return Milliseconds(llround(search_ms.count()));
}

size_t minimum_bits_of(const Json& json) {
    const auto* const minimum_bits = json.find("minimum_bits");

    if (nullptr == minimum_bits) {
        return 0;
    }

    if (!minimum_bits->is_integer() || minimum_bits->integer() < 0
        || minimum_bits->integer() > max_minimum_bits) {
        throw refusal("minimum_bits", "be a whole number from 0 to " + to_string(max_minimum_bits));
    }

    return static_cast<size_t>(minimum_bits->integer());
}

void check_length(string_view member, const string& normalized) {
    size_t characters = 0;

    for (size_t cursor = 0; cursor < normalized.size(); ++characters) {
        (void)Converter::next_code_point(normalized, cursor);
    }

    if (characters < min_password_characters) {
        throw refusal(member, "be at least " + to_string(min_password_characters) + " characters");
    }
}

} // namespace

namespace protocol {

IdentityRequest IdentityRequest::parse(string_view text) {
    const auto json = object_in(text, "An identity to make");
    IdentityRequest request(json, key_bits_of(json));

    check_length(password_member, Nfc::normalize(request.m_password));
    return request;
}

IdentityRequest IdentityRequest::parse_takeover(string_view text) {
    return {object_in(text, "A fallback to take over"), nullopt};
}

IdentityRequest::IdentityRequest(const Json& json, optional<size_t> key_bits)
    : m_username(text_of(json, "username"))
    , m_password(text_of(json, password_member))
    , m_fallback_password(text_of(json, fallback_password_member))
    , m_key_bits(key_bits)
    , m_search_ms(search_time_of(json))
    , m_minimum_bits(minimum_bits_of(json)) {
    const auto normalized_fallback = Nfc::normalize(m_fallback_password);

    if (m_password.empty()) {
        throw refusal(password_member, "not be empty");
    }

    check_length(fallback_password_member, normalized_fallback);

    // A key is derived from each once normalized, so two that differ only in
    // how their characters are composed are one password.
    if (Nfc::normalize(m_password) == normalized_fallback) {
        throw refusal(fallback_password_member, "not be the password");
    }
}

const string& IdentityRequest::username() const noexcept {
    return m_username;
}

const string& IdentityRequest::password() const noexcept {
    return m_password;
}

const string& IdentityRequest::fallback_password() const noexcept {
    return m_fallback_password;
}

const optional<size_t>& IdentityRequest::key_bits() const noexcept {
    return m_key_bits;
}

IdentityRequest::Milliseconds IdentityRequest::search_ms() const noexcept {
    return m_search_ms;
}

size_t IdentityRequest::minimum_bits() const noexcept {
    return m_minimum_bits;
}

IdentityRequest::operator string() const {
    if (!m_key_bits) {
        return "fallback to take over for " + m_username;
    }

    return "identity of " + to_string(*m_key_bits) + " bits for " + m_username;
}

} // namespace protocol
