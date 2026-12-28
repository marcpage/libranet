#pragma once

#include <string>
#include <string_view>

#include <openssl/types.h>

#include "IEncryptKey.hpp"
#include "OpenSsl.hpp"

namespace crypto {

// RSAES-OAEP with SHA-256, and MGF1 over it, built on OpenSSL, as Apple's
// Security framework and the Python node encrypt with. It takes no
// initialization vector, and ignores any it is given.
class RsaEncryptKeyOpenSsl : public IEncryptKey {
public:
    RsaEncryptKeyOpenSsl(OpenSslKey key, bool has_private);

    [[nodiscard]] Data encrypt(std::string_view plaintext,
                               const InitializationVector& initialization_vector) const override;
    [[nodiscard]] std::string
    decrypt(const Data& ciphertext,
            const InitializationVector& initialization_vector) const override;

    ~RsaEncryptKeyOpenSsl() override = default;
    RsaEncryptKeyOpenSsl(RsaEncryptKeyOpenSsl&&) noexcept = default;
    RsaEncryptKeyOpenSsl& operator=(RsaEncryptKeyOpenSsl&&) noexcept = default;

    RsaEncryptKeyOpenSsl(const RsaEncryptKeyOpenSsl&) = delete;
    RsaEncryptKeyOpenSsl& operator=(const RsaEncryptKeyOpenSsl&) = delete;

private:
    OpenSslKey m_key;
    bool m_has_private;
};

} // namespace crypto
