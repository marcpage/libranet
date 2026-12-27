#include "RsaSignKeyOpenSsl.hpp"

#include <cstddef>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/rsa.h>
#include <openssl/types.h>

#include "ISignKey.hpp"
#include "OpenSsl.hpp"
#include "RsaPemOpenSsl.hpp"

using crypto::OpenSslError;
using std::make_unique;
using std::runtime_error;
using std::size_t;
using std::string;
using std::string_view;

namespace {

// The context belongs to the message context that made it.
void use_pss(EVP_PKEY_CTX* context) {
    if (EVP_PKEY_CTX_set_rsa_padding(context, RSA_PKCS1_PSS_PADDING) <= 0
        || EVP_PKEY_CTX_set_rsa_mgf1_md(context, EVP_sha256()) <= 0
        || EVP_PKEY_CTX_set_rsa_pss_saltlen(context, RSA_PSS_SALTLEN_DIGEST) <= 0) {
        throw OpenSslError("Failed to set up RSA PSS");
    }
}

} // namespace

namespace crypto {

// cppcheck-suppress duplInheritedMember
ISignKey::Ptr RsaSignKeyOpenSsl::from_pem(string_view pem) {
    auto [key, has_private] = RsaPemOpenSsl::from_pem(pem);

    return make_unique<RsaSignKeyOpenSsl>(std::move(key), has_private);
}

RsaSignKeyOpenSsl::RsaSignKeyOpenSsl(OpenSslKey key, bool has_private)
    : m_key(std::move(key)), m_has_private(has_private) {}

ISignKey::Data RsaSignKeyOpenSsl::sign(string_view data) const {
    if (!m_has_private) {
        throw runtime_error("RSA private key required for signing");
    }

    const MessageContext context(EVP_MD_CTX_new());
    EVP_PKEY_CTX* key_context = nullptr;

    if (!context
        || EVP_DigestSignInit(context.get(), &key_context, EVP_sha256(), nullptr, m_key.get())
               != 1) {
        throw OpenSslError("Failed to start signing with an RSA key");
    }

    use_pss(key_context);

    Data signature(static_cast<size_t>(EVP_PKEY_get_size(m_key.get())));
    auto length = signature.size();

    if (EVP_DigestSign(context.get(), OpenSslBytes::of(signature), &length,
                       OpenSslBytes::of(data), data.size())
        != 1) {
        throw OpenSslError("RSA PSS signature creation failed");
    }

    signature.resize(length);
    return signature;
}

bool RsaSignKeyOpenSsl::verify(string_view data, const Data& signature) const {
    const MessageContext context(EVP_MD_CTX_new());
    EVP_PKEY_CTX* key_context = nullptr;

    if (!context
        || EVP_DigestVerifyInit(context.get(), &key_context, EVP_sha256(), nullptr, m_key.get())
               != 1) {
        throw OpenSslError("Failed to start verifying with an RSA key");
    }

    use_pss(key_context);

    const auto result = EVP_DigestVerify(context.get(), OpenSslBytes::of(signature),
                                         signature.size(), OpenSslBytes::of(data), data.size());

    // A signature that does not match leaves an error in OpenSSL's queue.
    ERR_clear_error();
    return 1 == result;
}

string RsaSignKeyOpenSsl::public_pem() const {
    return RsaPemOpenSsl::public_pem(m_key.get());
}

string RsaSignKeyOpenSsl::private_pem() const {
    if (!m_has_private) {
        throw runtime_error("RSA private key not available");
    }

    return RsaPemOpenSsl::private_pem(m_key.get());
}

string RsaSignKeyOpenSsl::id() const {
    return "rsa-pss-sha256";
}

bool RsaSignKeyOpenSsl::has_private_key() const noexcept {
    return m_has_private;
}

} // namespace crypto
