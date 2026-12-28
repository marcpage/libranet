#include "RsaPemOpenSsl.hpp"

#include <cstddef>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include <openssl/evp.h>
#include <openssl/types.h>
#include <openssl/x509.h>

#include "OpenSsl.hpp"
#include "Pem.hpp"

using crypto::OpenSslDer;
using crypto::OpenSslKey;
using crypto::Pem;
using std::byte;
using std::invalid_argument;
using std::string;
using std::string_view;
using std::vector;

namespace {

bool is_private_label(string_view label) {
    return Pem::private_key_label == label || Pem::rsa_private_key_label == label;
}

OpenSslKey read_der(const vector<byte>& der, string_view label) {
    if (is_private_label(label)) {
        return OpenSslDer::read_private_key(der);
    }

    if (Pem::public_key_label == label) {
        return OpenSslDer::read_public_key(der);
    }

    if (Pem::rsa_public_key_label == label) {
        return OpenSslDer::read_rsa_public_key(der);
    }

    throw invalid_argument("Unsupported or unrecognized PEM label: " + string(label));
}

} // namespace

namespace crypto {

string RsaPemOpenSsl::public_pem(const EVP_PKEY* key) {
    return Pem::wrap(Pem::public_key_label, OpenSslDer::write(key, i2d_PUBKEY));
}

string RsaPemOpenSsl::private_pem(const EVP_PKEY* key) {
    // i2d_PrivateKey() would write an RSA key in PKCS #1, its own older
    // form, so the key is put in PKCS #8 first.
    const OpenSslObject<PKCS8_PRIV_KEY_INFO, PKCS8_PRIV_KEY_INFO_free> info(
        EVP_PKEY2PKCS8(key));

    if (!info) {
        throw OpenSslError("Failed to put an RSA private key in PKCS #8");
    }

    return Pem::wrap(Pem::private_key_label,
                     OpenSslDer::write(info.get(), i2d_PKCS8_PRIV_KEY_INFO));
}

RsaPemOpenSsl::KeyPair RsaPemOpenSsl::from_pem(string_view pem) {
    auto [label, der_bytes] = Pem::unwrap(pem);
    KeyPair pair{read_der(der_bytes, label), is_private_label(label)};

    if (EVP_PKEY_is_a(pair.key.get(), "RSA") != 1) {
        throw invalid_argument("Not an RSA key");
    }

    return pair;
}

} // namespace crypto
