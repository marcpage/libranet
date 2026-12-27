#pragma once

#if __APPLE__

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <type_traits>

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
    // Releases a cryptor CommonCrypto made.
    struct CryptorRelease {
        void operator()(CCCryptorRef cryptor) const noexcept {
            CCCryptorRelease(cryptor);
        }
    };

    using Cryptor = std::unique_ptr<std::remove_pointer_t<CCCryptorRef>, CryptorRelease>;

    // AES's key sizes, in bytes.
    static constexpr std::size_t aes_128_key_bytes = 16;
    static constexpr std::size_t aes_192_key_bytes = 24;
    static constexpr std::size_t aes_256_key_bytes = 32;

    Data m_key;
    AesMode m_mode;
    AesPadding m_padding;

    [[nodiscard]] Data _process(CCOperation operation, std::string_view input,
                                const InitializationVector& vector) const;
    [[nodiscard]] std::size_t _process_cbc(CCOperation operation, std::string_view input,
                                           const InitializationVector& vector, Data& output) const;
    [[nodiscard]] std::size_t _process_ctr(CCOperation operation, std::string_view input,
                                           const InitializationVector& vector, Data& output) const;
    [[nodiscard]] std::size_t _process_ctr_part(CCOperation operation, std::string_view input,
                                                const InitializationVector& counter, Data& output,
                                                std::size_t offset) const;
    [[nodiscard]] static std::size_t _unpadded_size(const Data& decrypted, std::size_t size);
    [[nodiscard]] static std::uint64_t _low_count(const InitializationVector& counter);
    static void _carry_count(InitializationVector& counter);
};

} // namespace crypto

#endif // __APPLE__
