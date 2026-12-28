#pragma once

#if __APPLE__

#include <string>
#include <string_view>

#include <Security/Security.h>

#include "CFObject.hpp"
#include "IEncryptKey.hpp"

namespace crypto {

class RsaEncryptKeyMacos : public IEncryptKey {
public:
    RsaEncryptKeyMacos(SecKeyRef private_key, SecKeyRef public_key);

    [[nodiscard]] Data encrypt(std::string_view plaintext,
                               const InitializationVector& initialization_vector) const override;
    [[nodiscard]] std::string
    decrypt(const Data& ciphertext,
            const InitializationVector& initialization_vector) const override;

    ~RsaEncryptKeyMacos() override = default;
    RsaEncryptKeyMacos(RsaEncryptKeyMacos&&) noexcept = default;
    RsaEncryptKeyMacos& operator=(RsaEncryptKeyMacos&&) noexcept = default;

    RsaEncryptKeyMacos(const RsaEncryptKeyMacos&) = delete;
    RsaEncryptKeyMacos& operator=(const RsaEncryptKeyMacos&) = delete;

private:
    CFObject<SecKeyRef> m_private_key;
    CFObject<SecKeyRef> m_public_key;
};

} // namespace crypto

#endif // __APPLE__
