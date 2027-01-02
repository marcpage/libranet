#include "SignedBundle.hpp"

#include <cstddef>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <openssl/evp.h>

#include "Bundle.hpp"
#include "crypto/Base64.hpp"
#include "crypto/ISignKey.hpp"
#include "crypto/OpenSsl.hpp"
#include "crypto/Pem.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"
#include "types/Constants.hpp"
#include "types/Converter.hpp"
#include "types/Json.hpp"

using bundle::Bundle;
using bundle::SignedBundle;
using crypto::Base64;
using crypto::ISignKey;
using crypto::OpenSslDer;
using crypto::Pem;
using std::byte;
using std::invalid_argument;
using std::nullopt;
using std::optional;
using std::runtime_error;
using std::size_t;
using std::string;
using std::string_view;
using std::to_string;
using std::vector;
using storage::IDataSource;
using storage::Identifier;
using types::Converter;
using types::Json;
using types::max_public_key_size;

namespace {

// The one algorithm contents are hashed with (BundleSpecification §5).
constexpr auto hash_algorithm = Identifier::sha256;

// The members of a signed bundle that Bundle does not name.
constexpr auto algorithm_member = "algorithm";
constexpr auto hash_member = "hash";
constexpr auto signer_member = "signer";

// A person's key has at least this many bits (HttpApi §11.3).
constexpr int min_rsa_bits = 2'048;

// MARK: Fields

string text_field(const Json& object, const string& key) {
    if (!object.has(key) || !object.at(key).is_string()) {
        throw invalid_argument("A signed bundle's \"" + key + "\" must be a string");
    }

    return object.at(key).string();
}

Identifier signer_of(const Json& object) {
    (void)text_field(object, signer_member);

    auto signer = Identifier::try_from_json(object.at(signer_member));

    if (!signer) {
        throw invalid_argument("A signed bundle's \"signer\" must be the path of a key, under a "
                               "hash algorithm the node knows");
    }

    return *std::move(signer);
}

vector<byte> signature_of(const Json& object) {
    const auto encoded = text_field(object, Bundle::signature_member);

    try {
        return Base64::decode(encoded);
    } catch (const invalid_argument& error) {
        throw invalid_argument(string("A signed bundle's \"signature\" must be base64: ")
                               + error.what());
    }
}

// MARK: Keys

// Throws invalid_argument unless pem is a public key in SubjectPublicKeyInfo,
// and, if it is an RSA key, one large enough.
void check_public_key(string_view pem) {
    const auto [label, der] = Pem::unwrap(pem);

    if (label != Pem::public_key_label) {
        throw invalid_argument("Not a public key, but a PEM labeled " + label);
    }

    const auto key = OpenSslDer::read_public_key(der);

    if (1 == EVP_PKEY_is_a(key.get(), "RSA") && EVP_PKEY_get_bits(key.get()) < min_rsa_bits) {
        throw invalid_argument("An RSA key of under " + to_string(min_rsa_bits) + " bits");
    }
}

// The key pem is, whose kind says how a signature under it is checked. Throws
// invalid_argument for any but an RSA key that is large enough, or an Ed25519
// key that is not of small order.
ISignKey::Ptr key_of(string_view pem) {
    check_public_key(pem);

    try {
        return ISignKey::from_pem(pem);
    } catch (const runtime_error& error) {
        // How Apple's framework turns down a key that it cannot use.
        throw invalid_argument(error.what());
    }
}

// The key signer names, read from body as the store holds it. Throws
// Unverified for a body that is not one.
ISignKey::Ptr signer_key(const Identifier& signer, const IDataSource::Data& body) {
    const auto content = signer.content_of(body, max_public_key_size);

    if (!content) {
        throw SignedBundle::Unverified("What is held as the signer's key does not hash to "
                                       + signer.to_string());
    }

    try {
        return key_of(Converter::text_of(*content));
    } catch (const invalid_argument& error) {
        throw SignedBundle::Unverified("The signer " + signer.to_string()
                                       + " is no key that may sign: " + error.what());
    }
}

} // namespace

namespace bundle {

SignedBundle SignedBundle::parse(string_view data) {
    const auto object = Json::parse_utf8(data, "A signed bundle");

    if (!object.is_object() || !object.has(Bundle::signature_member)) {
        throw invalid_argument("A signed bundle must be a JSON object with a \"signature\"");
    }

    if (text_field(object, algorithm_member) != hash_algorithm) {
        throw invalid_argument("A signed bundle must be hashed with sha256, not "
                               + text_field(object, algorithm_member));
    }

    return SignedBundle(signer_of(object), text_field(object, Bundle::contents_member),
                        text_field(object, hash_member), signature_of(object));
}

SignedBundle SignedBundle::sign(string contents, const ISignKey& key) {
    if (!Converter::is_utf8(contents)) {
        throw invalid_argument("What a signed bundle signs must be UTF-8");
    }

    // An RSA key hashes what it is given, so that it signs the hash.
    auto signature = key.sign(contents);
    auto hash = Identifier::of(Converter::bytes_of(contents)).hash();

    return SignedBundle(Identifier::of(Converter::bytes_of(key.public_pem())),
                        std::move(contents), std::move(hash), std::move(signature));
}

const Identifier& SignedBundle::signer() const noexcept {
    return m_signer;
}

optional<string> SignedBundle::contents(const IDataSource& store) const {
    // First, so that no key is asked for to check what cannot be right.
    if (Identifier::of(Converter::bytes_of(m_contents)).hash() != m_hash) {
        throw Unverified("The \"hash\" of what " + m_signer.to_string()
                         + " signed is not the hash of its \"contents\"");
    }

    const auto body = store.get(m_signer);

    if (!body) {
        return nullopt;
    }

    // An RSA key hashes what it is given, so that it checks the signature
    // over the hash, and an Ed25519 key takes it as it is.
    if (!signer_key(m_signer, *body)->verify(m_contents, m_signature)) {
        throw Unverified("The signature of " + m_signer.to_string() + " does not verify");
    }

    return m_contents;
}

string SignedBundle::to_string() const {
    const Json object(Json::Object{
        {algorithm_member, string(hash_algorithm)},
        {Bundle::contents_member, m_contents},
        {hash_member, m_hash},
        {Bundle::signature_member, Base64::encode(m_signature)},
        {signer_member, m_signer.to_string()},
    });

    return object.to_ascii_string();
}

SignedBundle::SignedBundle(Identifier signer, string contents, string hash, vector<byte> signature)
    : m_signer(std::move(signer))
    , m_contents(std::move(contents))
    , m_hash(std::move(hash))
    , m_signature(std::move(signature)) {}

} // namespace bundle
