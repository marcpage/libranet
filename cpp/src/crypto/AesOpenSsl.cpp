#include "AesOpenSsl.hpp"

#include <cstddef>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/types.h>

#include "IEncryptKey.hpp"
#include "OpenSsl.hpp"

using crypto::IEncryptKey;
using std::invalid_argument;
using std::numeric_limits;
using std::size_t;
using std::string;
using std::string_view;

namespace {

using AesMode = IEncryptKey::AesMode;

// AES's key sizes, in bytes.
constexpr size_t aes_128_key_size = 16;
constexpr size_t aes_192_key_size = 24;
constexpr size_t aes_256_key_size = 32;

const EVP_CIPHER* cipher_of(size_t key_size, AesMode mode) {
    const auto cbc = AesMode::Cbc == mode;

    switch (key_size) {
        case aes_128_key_size: return cbc ? EVP_aes_128_cbc() : EVP_aes_128_ctr();
        case aes_192_key_size: return cbc ? EVP_aes_192_cbc() : EVP_aes_192_ctr();
        case aes_256_key_size: return cbc ? EVP_aes_256_cbc() : EVP_aes_256_ctr();
        default: throw invalid_argument("Invalid AES key size. Must be 128, 192, or 256 bits");
    }
}

} // namespace

namespace crypto {

AesOpenSsl::AesOpenSsl(Data key, AesMode mode, AesPadding padding)
    : m_key(std::move(key)), m_padding(padding), m_cipher(cipher_of(m_key.size(), mode)) {}

// The key is wiped from memory once it is no longer needed.
AesOpenSsl::~AesOpenSsl() {
    OPENSSL_cleanse(m_key.data(), m_key.size());
}

IEncryptKey::Data AesOpenSsl::encrypt(string_view plaintext,
                                      const InitializationVector& vector) const {
    return _process(true, OpenSslBytes::of(plaintext), plaintext.size(), vector);
}

string AesOpenSsl::decrypt(const Data& ciphertext,
                           const InitializationVector& vector) const {
    const auto plaintext = _process(false, OpenSslBytes::of(ciphertext), ciphertext.size(), vector);
    string text(plaintext.size(), '\0');

    for (size_t index = 0; index < plaintext.size(); ++index) {
        text.at(index) = static_cast<char>(plaintext.at(index));
    }

    return text;
}

IEncryptKey::Data AesOpenSsl::_process(bool encrypting, const unsigned char* input,
                                       size_t size,
                                       const InitializationVector& vector) const {
    if (!vector.empty() && vector.size() != aes_block_size) {
        throw invalid_argument("An AES initialization vector must be 16 bytes");
    }

    if (size > static_cast<size_t>(numeric_limits<int>::max()) - aes_block_size) {
        throw invalid_argument("Too much to encrypt or decrypt with AES at once");
    }

    const InitializationVector zeros(aes_block_size);
    const Context context(EVP_CIPHER_CTX_new());

    if (!context
        || EVP_CipherInit_ex2(context.get(), m_cipher, OpenSslBytes::of(m_key),
                              OpenSslBytes::of(vector.empty() ? zeros : vector),
                              encrypting ? 1 : 0, nullptr)
               != 1
        || EVP_CIPHER_CTX_set_padding(context.get(), AesPadding::Pkcs7 == m_padding ? 1 : 0)
               != 1) {
        throw OpenSslError("Failed to start AES");
    }

    // Padding adds at most a block.
    Data output(size + aes_block_size);
    int updated = 0;
    int finished = 0;

    if (EVP_CipherUpdate(context.get(), OpenSslBytes::of(output), &updated, input,
                         static_cast<int>(size))
            != 1
        || EVP_CipherFinal_ex(context.get(),
                              OpenSslBytes::of(output, static_cast<size_t>(updated)),
                              &finished)
               != 1) {
        throw OpenSslError(encrypting ? "AES encryption failed" : "AES decryption failed");
    }

    output.resize(static_cast<size_t>(updated) + static_cast<size_t>(finished));
    return output;
}

} // namespace crypto
