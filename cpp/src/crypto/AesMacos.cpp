#if __APPLE__

#include "AesMacos.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

#include <CommonCrypto/CommonCryptoError.h>
#include <CommonCrypto/CommonCryptor.h>

#include "IEncryptKey.hpp"
#include "types/Constants.hpp"
#include "types/Converter.hpp"

using crypto::IEncryptKey;
using std::byte;
using std::invalid_argument;
using std::remove_pointer_t;
using std::runtime_error;
using std::size_t;
using std::string;
using std::string_view;
using std::to_integer;
using std::to_string;
using std::uint64_t;
using std::unique_ptr;
using types::bits_per_byte;
using types::Converter;

namespace {

using AesPadding = IEncryptKey::AesPadding;
using Data = IEncryptKey::Data;
using InitializationVector = IEncryptKey::InitializationVector;

// Releases a cryptor CommonCrypto made.
struct CryptorRelease {
    void operator()(CCCryptorRef cryptor) const noexcept {
        CCCryptorRelease(cryptor);
    }
};

using Cryptor = unique_ptr<remove_pointer_t<CCCryptorRef>, CryptorRelease>;

// How long the first size bytes of decrypted are without the PKCS #7 padding
// that ends them: n bytes, each n, for n from 1 to the block size. The whole
// last block is checked whatever n is, so that the time a check takes does
// not tell what it found.
size_t unpadded_size(const Data& decrypted, size_t size) {
    constexpr size_t block_size = kCCBlockSizeAES128;

    if (size < block_size) {
        throw runtime_error("AES-CBC decryption found no padding");
    }

    const auto padding = to_integer<size_t>(decrypted.at(size - 1));
    auto bad = static_cast<size_t>(0 == padding)
               | static_cast<size_t>(padding > block_size);

    for (size_t index = 1; index <= block_size; ++index) {
        const auto in_padding = static_cast<size_t>(index <= padding);

        bad |= in_padding * (to_integer<size_t>(decrypted.at(size - index)) ^ padding);
    }

    if (bad != 0) {
        throw runtime_error("AES-CBC decryption found bad padding");
    }

    return size - padding;
}

size_t process_cbc(const Data& key, AesPadding padding, CCOperation operation, string_view input,
                   const InitializationVector& initialization_vector, Data& output) {
    // CommonCrypto removes padding without checking it, so it decrypts with
    // none, and the padding is checked and removed here.
    const bool padded = AesPadding::Pkcs7 == padding;
    const CCOptions options = (padded && kCCEncrypt == operation) ? kCCOptionPKCS7Padding : 0;
    size_t data_moved = 0;

    const CCCryptorStatus status = CCCrypt(
        operation, kCCAlgorithmAES, options,
        key.data(), key.size(),
        initialization_vector.empty() ? nullptr : initialization_vector.data(),
        input.data(), input.size(),
        output.data(), output.size(), &data_moved);

    if (status != kCCSuccess) {
        throw runtime_error("AES-CBC operation failed with status: "
                            + to_string(status));
    }

    return (padded && kCCDecrypt == operation) ? unpadded_size(output, data_moved) : data_moved;
}

// The low 64 bits of the counter block, big-endian.
uint64_t low_count(const InitializationVector& counter) {
    constexpr size_t half = kCCBlockSizeAES128 / 2;
    uint64_t low = 0;

    for (size_t index = half; index < kCCBlockSizeAES128; ++index) {
        low = (low << bits_per_byte) | to_integer<uint64_t>(counter.at(index));
    }

    return low;
}

// The counter block after the low 64 bits wrap around: those are zero, and
// the high 64 bits are one more, big-endian.
void carry_count(InitializationVector& counter) {
    constexpr size_t half = kCCBlockSizeAES128 / 2;

    for (size_t index = half; index < kCCBlockSizeAES128; ++index) {
        counter.at(index) = byte{0};
    }

    for (size_t index = half; index-- > 0;) {
        const auto incremented = to_integer<unsigned int>(counter.at(index)) + 1U;

        counter.at(index) = static_cast<byte>(incremented);

        if (counter.at(index) != byte{0}) {
            break;
        }
    }
}

// The output is written from offset, which is before its end: it has room
// for a block more than the whole input.
size_t process_ctr_part(const Data& key, CCOperation operation, string_view input,
                        const InitializationVector& counter, Data& output, size_t offset) {
    size_t update_moved = 0;
    size_t final_moved = 0;
    CCCryptorRef created = nullptr;
    CCCryptorStatus status = CCCryptorCreateWithMode(
        operation, kCCModeCTR, kCCAlgorithmAES, ccNoPadding,
        counter.data(),
        key.data(), key.size(),
        nullptr, 0, 0, kCCModeOptionCTR_BE, &created);
    const Cryptor cryptor(created);

    if (status != kCCSuccess) {
        throw runtime_error("Failed to create AES-CTR cryptor. Status: "
                            + to_string(status));
    }

    status = CCCryptorUpdate(cryptor.get(), input.data(), input.size(), &output.at(offset),
                             output.size() - offset, &update_moved);

    if (status != kCCSuccess) {
        throw runtime_error("AES-CTR update failed with status: "
                            + to_string(status));
    }

    status = CCCryptorFinal(cryptor.get(), &output.at(offset + update_moved),
                            output.size() - offset - update_moved, &final_moved);

    if (status != kCCSuccess) {
        throw runtime_error("AES-CTR final failed with status: "
                            + to_string(status));
    }

    return update_moved + final_moved;
}

// CommonCrypto counts up through only the low 64 bits of the counter block,
// where OpenSSL and the Python node carry into the high 64 bits. So where
// the low 64 bits would wrap around, the rest is processed again from the
// counter that carries. No message is long enough to wrap them twice.
size_t process_ctr(const Data& key, CCOperation operation, string_view input,
                   const InitializationVector& initialization_vector, Data& output) {
    constexpr size_t block_size = kCCBlockSizeAES128;
    // An empty initialization vector is all zeros, as CommonCrypto takes a
    // null one.
    InitializationVector counter =
        initialization_vector.empty() ? InitializationVector(block_size) : initialization_vector;

    if (counter.size() != block_size) {
        throw invalid_argument("An AES initialization vector must be 16 bytes");
    }

    const auto low = low_count(counter);
    const uint64_t blocks_before_wrap = 0 - low;
    const auto blocks = (input.size() + block_size - 1) / block_size;

    if (0 == low || blocks <= blocks_before_wrap) {
        return process_ctr_part(key, operation, input, counter, output, 0);
    }

    const auto first_size = static_cast<size_t>(blocks_before_wrap) * block_size;
    const auto first_moved = process_ctr_part(key, operation, input.substr(0, first_size), counter,
                                              output, 0);

    carry_count(counter);
    return first_moved
           + process_ctr_part(key, operation, input.substr(first_size), counter, output,
                              first_moved);
}

} // namespace

namespace crypto {

AesMacos::AesMacos(Data key, AesMode mode, AesPadding padding)
    : m_key(std::move(key))
    , m_mode(mode)
    , m_padding(padding) {
    if (m_key.size() != aes_128_key_size && m_key.size() != aes_192_key_size
        && m_key.size() != aes_256_key_size) {
        throw invalid_argument(
            "Invalid AES key size. Must be 128, 192, or 256 bits");
    }
}

IEncryptKey::Data AesMacos::encrypt(string_view plaintext,
                                    const InitializationVector& initialization_vector) const {
    return _process(kCCEncrypt, plaintext, initialization_vector);
}

string AesMacos::decrypt(const Data& ciphertext,
                         const InitializationVector& initialization_vector) const {
    const auto input = Converter::text_of(ciphertext);

    return Converter::text_of(_process(kCCDecrypt, input, initialization_vector));
}

IEncryptKey::Data AesMacos::_process(CCOperation operation, string_view input,
                                     const InitializationVector& initialization_vector) const {
    if (m_mode != AesMode::Cbc && m_mode != AesMode::Ctr) {
        throw runtime_error("Only Cbc and Ctr supported");
    }

    const size_t buffer_size = input.size() + kCCBlockSizeAES128;
    Data output(buffer_size);
    const auto data_moved =
        AesMode::Cbc == m_mode
            ? process_cbc(m_key, m_padding, operation, input, initialization_vector, output)
            : process_ctr(m_key, operation, input, initialization_vector, output);

    output.resize(data_moved);
    return output;
}

} // namespace crypto

#endif // __APPLE__
