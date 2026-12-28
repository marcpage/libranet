#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace crypto {

class IEncryptKey {
public:
    using Ptr = std::unique_ptr<IEncryptKey>;
    using Data = std::vector<std::byte>;
    using InitializationVector = std::vector<std::byte>;

    // AES's block size, which is also an initialization vector's, and its key
    // sizes, in bytes.
    static constexpr std::size_t aes_block_size = 16;
    static constexpr std::size_t aes_128_key_size = 16;
    static constexpr std::size_t aes_192_key_size = 24;
    static constexpr std::size_t aes_256_key_size = 32;

    enum class AesMode : std::uint8_t {
        Cbc,
        Ctr,
    };
    enum class AesPadding : std::uint8_t {
        Pkcs7,
        None,
    };

    [[nodiscard]] static Ptr Aes(const Data& raw_key, AesMode mode, AesPadding padding);

    [[nodiscard]] virtual Data encrypt(std::string_view plaintext,
                                       const InitializationVector& vector) const = 0;
    [[nodiscard]] virtual std::string decrypt(const Data& ciphertext,
                                              const InitializationVector& vector) const = 0;

    virtual ~IEncryptKey() = default;
    IEncryptKey(IEncryptKey&&) noexcept = default;
    IEncryptKey& operator=(IEncryptKey&&) noexcept = default;

    IEncryptKey(const IEncryptKey&) = delete;
    IEncryptKey& operator=(const IEncryptKey&) = delete;

protected:
    IEncryptKey() = default;
};

} // namespace crypto
