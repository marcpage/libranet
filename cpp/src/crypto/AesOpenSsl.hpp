#pragma once

#include <cstddef>
#include <string>
#include <string_view>

#include <openssl/evp.h>
#include <openssl/types.h>

#include "IEncryptKey.hpp"
#include "OpenSsl.hpp"

namespace crypto {

// AES in CBC or CTR mode, built on OpenSSL. As with Apple's CommonCrypto,
// an empty initialization vector is all zeros, and CTR counts up through
// the whole 16-byte block, big-endian.
class AesOpenSsl : public IEncryptKey {
public:
    AesOpenSsl(Data key, AesMode mode, AesPadding padding);
    ~AesOpenSsl() override;

    [[nodiscard]] Data encrypt(std::string_view plaintext,
                               const InitializationVector& vector) const override;
    [[nodiscard]] std::string decrypt(const Data& ciphertext,
                                      const InitializationVector& vector) const override;

    AesOpenSsl(AesOpenSsl&&) noexcept = default;
    AesOpenSsl& operator=(AesOpenSsl&&) noexcept = default;

    AesOpenSsl(const AesOpenSsl&) = delete;
    AesOpenSsl& operator=(const AesOpenSsl&) = delete;

private:
    using Context = OpenSslObject<EVP_CIPHER_CTX, EVP_CIPHER_CTX_free>;

    // AES's key sizes, and its block size, which is also an initialization
    // vector's, in bytes.
    static constexpr std::size_t aes_128_key_size = 16;
    static constexpr std::size_t aes_192_key_size = 24;
    static constexpr std::size_t aes_256_key_size = 32;
    static constexpr std::size_t aes_block_size = 16;

    Data m_key;
    AesPadding m_padding;
    const EVP_CIPHER* m_cipher;

    [[nodiscard]] static const EVP_CIPHER* _cipher(std::size_t key_size, AesMode mode);
    [[nodiscard]] Data _process(bool encrypting, const unsigned char* input, std::size_t size,
                                const InitializationVector& vector) const;
};

} // namespace crypto
