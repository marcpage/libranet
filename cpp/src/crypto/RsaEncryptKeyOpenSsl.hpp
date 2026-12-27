#pragma once

#include <string>
#include <string_view>

#include <openssl/evp.h>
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
                               const InitializationVector& vector) const override;
    [[nodiscard]] std::string decrypt(const Data& ciphertext,
                                      const InitializationVector& vector) const override;

    ~RsaEncryptKeyOpenSsl() override = default;
    RsaEncryptKeyOpenSsl(RsaEncryptKeyOpenSsl&&) noexcept = default;
    RsaEncryptKeyOpenSsl& operator=(RsaEncryptKeyOpenSsl&&) noexcept = default;

    RsaEncryptKeyOpenSsl(const RsaEncryptKeyOpenSsl&) = delete;
    RsaEncryptKeyOpenSsl& operator=(const RsaEncryptKeyOpenSsl&) = delete;

private:
    using KeyContext = OpenSslObject<EVP_PKEY_CTX, EVP_PKEY_CTX_free>;

    OpenSslKey m_key;
    bool m_has_private;

    [[nodiscard]] KeyContext _make_context() const;
    static void _use_oaep(EVP_PKEY_CTX* context);
};

} // namespace crypto
