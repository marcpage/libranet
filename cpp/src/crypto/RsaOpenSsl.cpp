#include "RsaOpenSsl.hpp"

#include <cstddef>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include <openssl/evp.h>
#include <openssl/rsa.h>
#include <openssl/types.h>

#include "IEncryptKey.hpp"
#include "IMultiKey.hpp"
#include "ISignKey.hpp"
#include "OpenSsl.hpp"
#include "RsaEncryptKeyOpenSsl.hpp"
#include "RsaPemOpenSsl.hpp"
#include "RsaSignKeyOpenSsl.hpp"

using crypto::OpenSslError;
using crypto::OpenSslKey;
using std::invalid_argument;
using std::make_unique;
using std::numeric_limits;
using std::runtime_error;
using std::size_t;
using std::string;
using std::string_view;

namespace {

// Another reference to the key: OpenSSL frees it once the last one goes.
OpenSslKey shared(EVP_PKEY* key) {
    if (EVP_PKEY_up_ref(key) != 1) {
        throw OpenSslError("Failed to share an RSA key");
    }

    return OpenSslKey(key);
}

} // namespace

namespace crypto {

// cppcheck-suppress duplInheritedMember
IMultiKey::Ptr RsaOpenSsl::from_pem(string_view pem) {
    auto [key, has_private] = RsaPemOpenSsl::from_pem(pem);

    return make_unique<RsaOpenSsl>(std::move(key), has_private);
}

IMultiKey::Ptr RsaOpenSsl::for_bit_size(size_t key_bits) {
    if (key_bits > static_cast<size_t>(numeric_limits<int>::max())) {
        throw invalid_argument("RSA key size out of range");
    }

    const OpenSslObject<EVP_PKEY_CTX, EVP_PKEY_CTX_free> context(
        EVP_PKEY_CTX_new_from_name(nullptr, "RSA", nullptr));
    EVP_PKEY* key = nullptr;

    if (!context || EVP_PKEY_keygen_init(context.get()) != 1
        || EVP_PKEY_CTX_set_rsa_keygen_bits(context.get(), static_cast<int>(key_bits)) <= 0
        || EVP_PKEY_generate(context.get(), &key) != 1) {
        throw OpenSslError("Failed to generate an RSA key");
    }

    return make_unique<RsaOpenSsl>(OpenSslKey(key), true);
}

RsaOpenSsl::RsaOpenSsl(OpenSslKey key, bool has_private)
    : m_key(std::move(key)), m_has_private(has_private) {}

ISignKey::Ptr RsaOpenSsl::RsaPssSha256() const {
    return make_unique<RsaSignKeyOpenSsl>(shared(m_key.get()), m_has_private);
}

IEncryptKey::Ptr RsaOpenSsl::RsaOaepSha256() const {
    return make_unique<RsaEncryptKeyOpenSsl>(shared(m_key.get()), m_has_private);
}

string RsaOpenSsl::public_pem() const {
    return RsaPemOpenSsl::public_pem(m_key.get());
}

string RsaOpenSsl::private_pem() const {
    if (!m_has_private) {
        throw runtime_error("RSA private key not available");
    }

    return RsaPemOpenSsl::private_pem(m_key.get());
}

string RsaOpenSsl::id() const {
    return "rsa";
}

} // namespace crypto
