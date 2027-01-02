#include "DropRequest.hpp"

#include <chrono>
#include <cmath>
#include <cstddef>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

#include "Credentials.hpp"
#include "RequestPassword.hpp"
#include "crypto/Base64.hpp"
#include "storage/Identifier.hpp"
#include "types/Converter.hpp"
#include "types/Json.hpp"

using crypto::Base64;
using protocol::Credentials;
using protocol::DropRequest;
using protocol::RequestPassword;
using std::get_if;
using std::invalid_argument;
using std::llround;
using std::monostate;
using std::size_t;
using std::string;
using std::string_view;
using std::chrono::duration;
using std::chrono::duration_cast;
using storage::Identifier;
using types::Converter;
using types::Json;

namespace {

using Milliseconds = DropRequest::Milliseconds;
using Seconds = duration<double>;

constexpr auto no_target = "A drop must be a JSON object whose \"target\" is a string, not empty";
constexpr auto not_base64 = "A drop's \"base64\" is not base64";

string seconds_out_of_range() {
    const auto longest = duration_cast<std::chrono::seconds>(DropRequest::max_search_ms);

    return "A drop's \"seconds\" must be from 0 to " + std::to_string(longest.count());
}

// The member of request named key, or null when it is left out or null.
const Json* given(const Json& request, string_view key) {
    const auto* const member = request.find(key);

    return nullptr == member || member->is_null() ? nullptr : member;
}

// Each of these throws invalid_argument for a member that is missing, when it
// must not be, or not of its type.

string target_of(const Json& request) {
    const auto* const target = request.find("target");

    if (nullptr == target || !target->is_string()) {
        throw invalid_argument(no_target);
    }

    return target->string();
}

// Base64::decode() takes padding before the end, which base64 does not have.
DropRequest::Content decoded(const string& base64) {
    const auto padding = base64.find('=');

    if (string::npos != padding && string::npos != base64.find_first_not_of('=', padding)) {
        throw invalid_argument(not_base64);
    }

    try {
        return Base64::decode(base64);
    } catch (const invalid_argument&) {
        throw invalid_argument(not_base64);
    }
}

DropRequest::Content content_of(const Json& request) {
    const auto* const text = given(request, "text");
    const auto* const base64 = given(request, "base64");

    if (nullptr != text && text->is_string() && nullptr == base64) {
        return Converter::bytes_of(text->string());
    }

    if (nullptr != base64 && base64->is_string() && nullptr == text) {
        return decoded(base64->string());
    }

    throw invalid_argument("A drop's content must be given as \"text\" or as \"base64\", "
                           "a string");
}

// To the nearest millisecond.
Milliseconds search_time_of(const Json& request) {
    const auto* const seconds = request.find("seconds");

    if (nullptr == seconds || !seconds->is_number()) {
        throw invalid_argument("A drop's \"seconds\" must be a number");
    }

    const Seconds asked(seconds->real());

    // Checked before it is rounded, which could bring it into range or overflow.
    if (asked < Seconds::zero() || asked > Seconds(DropRequest::max_search_ms)) {
        throw invalid_argument(seconds_out_of_range());
    }

    return Milliseconds(llround(duration<double, Milliseconds::period>(asked).count()));
}

// A negative number is given as one too large, which the constructor refuses.
size_t minimum_bits_of(const Json& request) {
    const auto* const minimum_bits = request.find("minimum_bits");

    if (nullptr == minimum_bits) {
        return 0;
    }

    if (!minimum_bits->is_integer()) {
        throw invalid_argument("A drop's \"minimum_bits\" must be an integer");
    }

    const auto bits = minimum_bits->integer();

    return bits < 0 ? DropRequest::max_minimum_bits + 1 : static_cast<size_t>(bits);
}

Identifier person_of(const Json& person) {
    if (!person.is_string()) {
        throw invalid_argument("A drop's \"for\" must be a string");
    }

    try {
        return Identifier::parse(person.string());
    } catch (const invalid_argument& error) {
        throw invalid_argument(string("A drop's \"for\" names no person: ") + error.what());
    }
}

// Only the members of one kind are taken, so that none asked for is passed over.
DropRequest::Encryption encryption_of(const Json& request) {
    const auto* const encrypt = given(request, "encrypt");

    if (nullptr == encrypt) {
        return monostate();
    }

    const auto* const person = encrypt->find("for");

    if (nullptr != person && 1 == encrypt->size()) {
        return person_of(*person);
    }

    if (nullptr != encrypt->find("username") && nullptr != encrypt->find("password")
        && 2 == encrypt->size()) {
        return Credentials::from_json(*encrypt);
    }

    throw invalid_argument("A drop's \"encrypt\" must be {\"for\": id} or "
                           "{\"username\": name, \"password\": password}");
}

} // namespace

namespace protocol {

DropRequest DropRequest::parse(string_view text) {
    const auto request = Json::parse_utf8(text, "A drop");

    // One at a time, as what is wrong first is what is said to be wrong.
    auto target = target_of(request);
    auto content = content_of(request);
    const auto search_ms = search_time_of(request);
    const auto minimum_bits = minimum_bits_of(request);

    return DropRequest(std::move(target), std::move(content), search_ms, minimum_bits,
                       encryption_of(request));
}

DropRequest::DropRequest(string target, Content content, Milliseconds search_ms,
                         size_t minimum_bits, Encryption encryption)
    : m_target(std::move(target))
    , m_content(std::move(content))
    , m_search_ms(search_ms)
    , m_minimum_bits(minimum_bits)
    , m_encryption(std::move(encryption)) {
    if (m_target.empty()) {
        throw invalid_argument(no_target);
    }

    if (m_search_ms < Milliseconds::zero() || m_search_ms > max_search_ms) {
        throw invalid_argument(seconds_out_of_range());
    }

    if (m_minimum_bits > max_minimum_bits) {
        throw invalid_argument("A drop's \"minimum_bits\" must be from 0 to "
                               + std::to_string(max_minimum_bits));
    }

    if (const auto* const credentials = get_if<Credentials>(&m_encryption)) {
        RequestPassword::check_new(credentials->password());
    }
}

const string& DropRequest::target() const noexcept {
    return m_target;
}

const DropRequest::Content& DropRequest::content() const noexcept {
    return m_content;
}

DropRequest::Milliseconds DropRequest::search_ms() const noexcept {
    return m_search_ms;
}

size_t DropRequest::minimum_bits() const noexcept {
    return m_minimum_bits;
}

const DropRequest::Encryption& DropRequest::encryption() const noexcept {
    return m_encryption;
}

DropRequest::operator string() const {
    auto text = "drop of " + std::to_string(m_content.size()) + " bytes at " + m_target
                + ", searching " + std::to_string(m_search_ms.count()) + " ms and for "
                + std::to_string(m_minimum_bits) + " bits";

    if (const auto* const person = get_if<Identifier>(&m_encryption)) {
        text += ", encrypted for " + person->to_string();
    } else if (const auto* const credentials = get_if<Credentials>(&m_encryption)) {
        text += ", encrypted by the " + string(*credentials);
    }

    return text;
}

} // namespace protocol
