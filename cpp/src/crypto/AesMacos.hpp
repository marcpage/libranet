#pragma once

#if __APPLE__

#include <cstddef>
#include <string>
#include <string_view>

#include <CommonCrypto/CommonCryptor.h>

#include "IEncryptKey.hpp"

namespace crypto {

class AesMacos : public IEncryptKey {
public:
    AesMacos(Data key, AesMode mode, AesPadding padding);

    [[nodiscard]] Data encrypt(std::string_view plaintext,
                               const InitializationVector& vector) const override;
    [[nodiscard]] std::string decrypt(const Data& ciphertext,
                                      const InitializationVector& vector) const override;

    ~AesMacos() override = default;
    AesMacos(AesMacos&&) noexcept = default;
    AesMacos& operator=(AesMacos&&) noexcept = default;

    AesMacos(const AesMacos&) = delete;
    AesMacos& operator=(const AesMacos&) = delete;

private:
    // AES's key sizes, in bytes.
    static constexpr std::size_t aes_128_key_bytes = 16;
    static constexpr std::size_t aes_192_key_bytes = 24;
    static constexpr std::size_t aes_256_key_bytes = 32;

    Data m_key;
    AesMode m_mode;
    AesPadding m_padding;

    [[nodiscard]] Data _process(CCOperation operation, std::string_view input,
                                const InitializationVector& vector) const;
};

} // namespace crypto

#endif // __APPLE__
