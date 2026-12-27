#include "Ed25519OpenSsl.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/types.h>
#include <openssl/x509.h>

#include "ISignKey.hpp"
#include "OpenSsl.hpp"
#include "Pem.hpp"
#include "types/Converter.hpp"

using std::byte;
using std::find;
using std::invalid_argument;
using std::make_unique;
using std::runtime_error;
using std::string;
using std::string_view;
using types::Converter;

namespace crypto {

ISignKey::Ptr Ed25519OpenSsl::create() {
    return make_unique<Ed25519OpenSsl>();
}

// cppcheck-suppress duplInheritedMember
ISignKey::Ptr Ed25519OpenSsl::from_pem(string_view pem) {
    auto [label, der_bytes] = Pem::unwrap(pem);

    if ("PRIVATE KEY" == label) {
        return make_unique<Ed25519OpenSsl>(OpenSslDer::read_private_key(der_bytes), true);
    }

    if ("PUBLIC KEY" == label) {
        return make_unique<Ed25519OpenSsl>(OpenSslDer::read_public_key(der_bytes), false);
    }

    throw invalid_argument("Unsupported or unrecognized PEM label: " + label);
}

Ed25519OpenSsl::Ed25519OpenSsl() : Ed25519OpenSsl(_generate(), true) {}

Ed25519OpenSsl::Ed25519OpenSsl(Key key, bool has_private)
    : m_key(std::move(key)), m_has_private(has_private) {
    if (!m_key || EVP_PKEY_is_a(m_key.get(), "ED25519") != 1) {
        throw invalid_argument("Not an Ed25519 key");
    }

    if (_has_small_order(m_key.get())) {
        throw invalid_argument("An Ed25519 key of small order, which anyone can sign for");
    }
}

Ed25519OpenSsl::Key Ed25519OpenSsl::_generate() {
    const OpenSslObject<EVP_PKEY_CTX, EVP_PKEY_CTX_free> context(
        EVP_PKEY_CTX_new_from_name(nullptr, "ED25519", nullptr));
    EVP_PKEY* key = nullptr;

    if (!context || EVP_PKEY_keygen_init(context.get()) != 1
        || EVP_PKEY_generate(context.get(), &key) != 1) {
        throw OpenSslError("Failed to generate an Ed25519 key");
    }

    return Key(key);
}

bool Ed25519OpenSsl::_has_small_order(const EVP_PKEY* key) {
    Data raw(raw_key_size);
    auto length = raw.size();

    if (EVP_PKEY_get_raw_public_key(key, OpenSslBytes::of(raw), &length) != 1
        || length != raw.size()) {
        throw OpenSslError("Failed to read an Ed25519 public key");
    }

    raw.back() &= byte{y_mask};

    const auto hex = Converter::hex_of(raw);

    return find(small_order_keys.begin(), small_order_keys.end(), hex)
           != small_order_keys.end();
}

ISignKey::Data Ed25519OpenSsl::sign(string_view data) const {
    if (!m_has_private) {
        throw runtime_error("Cannot sign: Ed25519 instance contains public key only");
    }

    const MessageContext context(EVP_MD_CTX_new());
    Data signature(signature_size);
    auto length = signature.size();

    if (!context
        || EVP_DigestSignInit(context.get(), nullptr, nullptr, nullptr, m_key.get()) != 1
        || EVP_DigestSign(context.get(), OpenSslBytes::of(signature), &length,
                          OpenSslBytes::of(data), data.size())
               != 1) {
        throw OpenSslError("Failed to sign with an Ed25519 key");
    }

    signature.resize(length);
    return signature;
}

bool Ed25519OpenSsl::verify(string_view data, const Data& signature) const {
    if (signature.size() != signature_size) {
        return false;
    }

    const MessageContext context(EVP_MD_CTX_new());

    if (!context
        || EVP_DigestVerifyInit(context.get(), nullptr, nullptr, nullptr, m_key.get()) != 1) {
        throw OpenSslError("Failed to start verifying with an Ed25519 key");
    }

    const auto result = EVP_DigestVerify(context.get(), OpenSslBytes::of(signature),
                                         signature.size(), OpenSslBytes::of(data), data.size());

    // A signature that does not match leaves an error in OpenSSL's queue.
    ERR_clear_error();
    return 1 == result;
}

string Ed25519OpenSsl::public_pem() const {
    return Pem::wrap("PUBLIC KEY", OpenSslDer::write(m_key.get(), i2d_PUBKEY));
}

string Ed25519OpenSsl::private_pem() const {
    if (!m_has_private) {
        throw runtime_error("No private key available");
    }

    // A key with no older form of its own, as Ed25519 has none, is written
    // in PKCS #8.
    return Pem::wrap("PRIVATE KEY", OpenSslDer::write(m_key.get(), i2d_PrivateKey));
}

string Ed25519OpenSsl::id() const {
    return "ed25519-key";
}

bool Ed25519OpenSsl::has_private_key() const noexcept {
    return m_has_private;
}

} // namespace crypto
