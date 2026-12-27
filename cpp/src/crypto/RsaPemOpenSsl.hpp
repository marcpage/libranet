#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include <openssl/evp.h>
#include <openssl/types.h>

#include "OpenSsl.hpp"

namespace crypto {

// RSA keys to and from PEM, with OpenSSL, written in the forms the Python node
// writes, and read in those or in PKCS #1.
class RsaPemOpenSsl {
public:
    // A key read from a PEM, and whether it holds the private key.
    struct KeyPair {
        OpenSslKey key;
        bool has_private = false;
    };

    [[nodiscard]] static std::string public_pem(const EVP_PKEY* key);
    [[nodiscard]] static std::string private_pem(const EVP_PKEY* key);
    [[nodiscard]] static KeyPair from_pem(std::string_view pem);

    RsaPemOpenSsl() = delete;
    ~RsaPemOpenSsl() = delete;
    RsaPemOpenSsl(const RsaPemOpenSsl&) = delete;
    RsaPemOpenSsl& operator=(const RsaPemOpenSsl&) = delete;
    RsaPemOpenSsl(RsaPemOpenSsl&&) = delete;
    RsaPemOpenSsl& operator=(RsaPemOpenSsl&&) = delete;

private:
    [[nodiscard]] static bool _is_private_label(std::string_view label);
    [[nodiscard]] static OpenSslKey _read_der(const std::vector<std::byte>& der,
                                              std::string_view label);
};

} // namespace crypto
