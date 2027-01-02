#include "PersonKey.hpp"

#include <array>
#include <ctime>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include <openssl/evp.h>

#include "bundle/Protection.hpp"
#include "crypto/IMultiKey.hpp"
#include "crypto/OpenSsl.hpp"
#include "crypto/Pem.hpp"
#include "storage/Identifier.hpp"
#include "types/Constants.hpp"
#include "types/Converter.hpp"
#include "types/Json.hpp"

using bundle::Protection;
using crypto::IMultiKey;
using crypto::OpenSslDer;
using crypto::Pem;
using people::PersonKey;
using std::array;
using std::invalid_argument;
using std::nullopt;
using std::optional;
using std::runtime_error;
using std::string;
using std::string_view;
using std::to_string;
using storage::Identifier;
using types::Converter;
using types::Json;
using types::min_person_key_bits;

namespace {

using Unusable = PersonKey::Unusable;

Json object_in(string_view text) {
    try {
        auto json = Json::parse_utf8(text, "An identity block");

        if (json.is_object()) {
            return json;
        }
    } catch (const invalid_argument& error) {
        throw Unusable(string("An identity block must be JSON: ") + error.what());
    }

    throw Unusable("An identity block must be a JSON object");
}

// The string that is block's member, or nothing when it has none.
optional<string> text_of(const Json& block, string_view member) {
    const auto* const value = block.find(member);

    if (nullptr == value || !value->is_string()) {
        return nullopt;
    }

    return value->string();
}

// Nothing for what is not a PEM of an RSA private key in PKCS #8. Why is not
// said, as that could give some of the key.
IMultiKey::Ptr try_read_key(string_view pem) {
    try {
        if (Pem::unwrap(pem).label != Pem::private_key_label) {
            return nullptr;
        }

        return IMultiKey::from_pem(pem);
    } catch (const invalid_argument&) {
        return nullptr;
    } catch (const runtime_error&) {
        // How OpenSSL and Apple's framework turn down a key they cannot use.
        return nullptr;
    }
}

int bits_of(const IMultiKey& key) {
    const auto public_key = OpenSslDer::read_public_key(Pem::unwrap(key.public_pem()).der_bytes);

    return EVP_PKEY_get_bits(public_key.get());
}

IMultiKey::Ptr key_of(const Json& block) {
    const auto pem = text_of(block, "private_key");
    auto key = pem ? try_read_key(*pem) : nullptr;

    if (!key) {
        throw Unusable("An identity block's \"private_key\" must be an RSA private key, as a PEM "
                       "of PKCS #8");
    }

    const auto bits = bits_of(*key);

    if (bits < min_person_key_bits) {
        throw Unusable("An identity block's key must have at least "
                       + to_string(min_person_key_bits) + " bits, not " + to_string(bits));
    }

    return key;
}

// Whether text is a time there is, in UTC to the second, as RFC 3339 §5.6
// writes it with "T" and "Z".
bool is_time(const string& text) {
    constexpr auto format = "%Y-%m-%dT%H:%M:%SZ";
    constexpr auto length = string_view("2026-10-10T14:03:22Z").size();
    std::tm time{};

    if (text.size() != length || nullptr == ::strptime(text.c_str(), format, &time)) {
        return false;
    }

    // timegm() makes a time there is of one there is not, as March 1 of
    // February 29 in most years, so that it is written another way.
    (void)::timegm(&time);

    array<char, length + 1> written{};

    return std::strftime(written.data(), written.size(), format, &time) == length
           && text == written.data();
}

string created_of(const Json& block) {
    auto created = text_of(block, "created");

    if (!created || !is_time(*created)) {
        throw Unusable("An identity block's \"created\" must be a UTC time to the second");
    }

    return *std::move(created);
}

// Nothing when block has no such member, or it is null.
optional<Identifier> identity_named(const Json& block, const string& member) {
    const auto* const value = block.find(member);

    if (nullptr == value || value->is_null()) {
        return nullopt;
    }

    auto named = Identifier::try_from_json(*value);

    if (!named) {
        throw Unusable("An identity block's \"" + member + "\" must be an id");
    }

    return named;
}

} // namespace

namespace people {

PersonKey PersonKey::open(string_view block, const Protection::Key& key) {
    return parse(key.open(Protection::parse(block), max_block_bytes));
}

PersonKey PersonKey::parse(string_view text) {
    const auto block = object_in(text);
    auto fallback = identity_named(block, "fallback");
    auto fallback_for = identity_named(block, "fallback_for");

    if (!fallback && !fallback_for) {
        throw Unusable(R"(An identity block must name a "fallback", a "fallback_for", or both)");
    }

    auto created = created_of(block);

    return PersonKey(key_of(block), std::move(created), std::move(fallback),
                     std::move(fallback_for));
}

const Identifier& PersonKey::id() const noexcept {
    return m_id;
}

const string& PersonKey::public_pem() const noexcept {
    return m_public_pem;
}

const IMultiKey& PersonKey::key() const noexcept {
    return *m_key;
}

const string& PersonKey::created() const noexcept {
    return m_created;
}

const optional<Identifier>& PersonKey::fallback() const noexcept {
    return m_fallback;
}

const optional<Identifier>& PersonKey::fallback_for() const noexcept {
    return m_fallback_for;
}

PersonKey::PersonKey(IMultiKey::Ptr key, string created, optional<Identifier> fallback,
                     optional<Identifier> fallback_for)
    : m_key(std::move(key))
    , m_public_pem(m_key->public_pem())
    , m_id(Identifier::of(Converter::bytes_of(m_public_pem)))
    , m_created(std::move(created))
    , m_fallback(std::move(fallback))
    , m_fallback_for(std::move(fallback_for)) {}

} // namespace people
