#include "PersonProtection.hpp"

#include <cstddef>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <openssl/crypto.h>
#include <openssl/rand.h>

#include "Cipher.hpp"
#include "crypto/IEncryptKey.hpp"
#include "crypto/OpenSsl.hpp"
#include "logger/Logger.hpp"
#include "storage/Zlib.hpp"
#include "types/Constants.hpp"
#include "types/Converter.hpp"

using bundle::Cipher;
using bundle::PersonProtection;
using crypto::IEncryptKey;
using crypto::OpenSslBytes;
using crypto::OpenSslError;
using std::byte;
using std::invalid_argument;
using std::runtime_error;
using std::size_t;
using std::string;
using std::string_view;
using std::to_string;
using storage::Zlib;
using types::bits_per_byte;
using types::Converter;

namespace {

using Data = std::vector<byte>;

// Between the ciphertext and its descriptor, and between that and the nonce of
// a drop. No descriptor or nonce holds one (BundleSpecification §6.4, §8.1).
constexpr char separator = '\0';

// How every descriptor for a person starts, whatever scheme it names; the one
// scheme read and written; and what comes before the key it carries
// (BundleSpecification §8.1).
constexpr string_view descriptor_prefix = "PK-";
constexpr string_view scheme = "PK-RSAOAEP256-AES256-CBC";
constexpr string_view key_prefix = "-KEY:";

constexpr auto block_size = IEncryptKey::aes_block_size;
constexpr auto key_size = IEncryptKey::aes_256_key_size;

// A person's key has at least this many bits (HttpApi §11.3).
constexpr size_t min_rsa_bits = 2'048;

// The key a block is encrypted with, which is its alone. It is wiped from
// memory as it goes out of scope.
class BlockKey {
public:
    [[nodiscard]] static BlockKey random() {
        string key(key_size, '\0');

        if (RAND_bytes(OpenSslBytes::of(key), static_cast<int>(key.size())) != 1) {
            throw OpenSslError("Failed to make a key for a block");
        }

        return BlockKey(std::move(key));
    }

    explicit BlockKey(string key)
        : m_key(std::move(key)) {}
    ~BlockKey() { OPENSSL_cleanse(m_key.data(), m_key.size()); }

    [[nodiscard]] const string& text() const noexcept { return m_key; }

    [[nodiscard]] IEncryptKey::Ptr cipher() const {
        auto key = Converter::bytes_of(m_key);
        auto cipher = Cipher::with_key(key);

        OPENSSL_cleanse(key.data(), key.size());
        return cipher;
    }

    BlockKey(const BlockKey&) = delete;
    BlockKey& operator=(const BlockKey&) = delete;
    BlockKey(BlockKey&&) = delete;
    BlockKey& operator=(BlockKey&&) = delete;

private:
    string m_key;
};

// The IV may be all zeros, since a block's key is never used again.
Data zeros() {
    return Data(block_size);
}

// MARK: Descriptors

bool is_descriptor(string_view text) {
    return text.substr(0, descriptor_prefix.size()) == descriptor_prefix;
}

// data without the nonce of a drop, when it ends in one: when what follows its
// last NUL is no descriptor.
string_view without_nonce(string_view data) {
    const auto last = data.rfind(separator);

    if (string_view::npos == last || is_descriptor(data.substr(last + 1))) {
        return data;
    }

    return data.substr(0, last);
}

// The encrypted key that descriptor carries. Throws invalid_argument for a
// descriptor the node does not know. It is not shown, since it may be any
// bytes.
Data wrapped_key_of(string_view descriptor) {
    const auto start = string(scheme) + string(key_prefix);

    if (descriptor.substr(0, start.size()) != start) {
        throw invalid_argument("A block's encryption for a person must be " + string(scheme)
                               + ", with a key");
    }

    const auto hex = descriptor.substr(start.size());

    try {
        if (!hex.empty()) {
            return Converter::bytes_of_hex(hex);
        }
    } catch (const invalid_argument& error) {
        lDebug << "Could not read the key of a block for a person:" << error.what();
    }

    throw invalid_argument("The key that a block for a person carries must be in hex");
}

// MARK: Contents

// Throws WrongKey unless private_key is the person's: RSAES-OAEP checks what it
// decrypts.
string unwrapped(const Data& wrapped_key, const IEncryptKey& private_key) {
    try {
        return private_key.decrypt(wrapped_key, {});
    } catch (const runtime_error& error) {
        lDebug << "Could not decrypt the key of a block for a person:" << error.what();
        throw PersonProtection::WrongKey("The block is not encrypted for this person");
    }
}

string decrypted(const Data& ciphertext, const BlockKey& key) {
    try {
        return key.cipher()->decrypt(ciphertext, zeros());
    } catch (const runtime_error& error) {
        lDebug << "Could not decrypt a block for a person:" << error.what();
        throw invalid_argument("The block for a person does not decrypt under the key it "
                               "carries");
    }
}

} // namespace

namespace bundle {

string PersonProtection::protect(string_view content, const IEncryptKey& public_key) {
    const auto key = BlockKey::random();
    const auto wrapped_key = public_key.encrypt(key.text(), {});

    // It is as long as the modulus of the key that encrypted it.
    if (wrapped_key.size() < min_rsa_bits / bits_per_byte) {
        throw invalid_argument("A person's key must have at least " + to_string(min_rsa_bits)
                               + " bits");
    }

    const auto compressed = Zlib::compress(Converter::bytes_of(content), Zlib::max_level);
    const auto ciphertext = key.cipher()->encrypt(Converter::text_of(compressed), zeros());

    return Converter::text_of(ciphertext) + separator + string(scheme) + string(key_prefix)
           + Converter::hex_of(wrapped_key);
}

PersonProtection PersonProtection::parse(string_view data) {
    const auto content = without_nonce(data);
    const auto end = content.rfind(separator);

    if (string_view::npos == end || !is_descriptor(content.substr(end + 1))) {
        throw invalid_argument("A block encrypted for a person must end in a NUL and a "
                               "descriptor");
    }

    auto wrapped_key = wrapped_key_of(content.substr(end + 1));

    if (0 == end || end % block_size != 0) {
        throw invalid_argument("What a block for a person holds must be whole AES blocks");
    }

    return PersonProtection(Converter::bytes_of(content.substr(0, end)), std::move(wrapped_key));
}

string PersonProtection::open(const IEncryptKey& private_key, size_t limit) const {
    const BlockKey key(unwrapped(m_wrapped_key, private_key));

    if (key.text().size() != key_size) {
        throw invalid_argument("The key that a block for a person carries is "
                               + to_string(key.text().size()) + " bytes, not "
                               + to_string(key_size));
    }

    const auto compressed = decrypted(m_ciphertext, key);
    const auto content = Zlib::decompress(Converter::bytes_of(compressed), limit);

    if (!content) {
        throw invalid_argument("The block for a person holds no zlib stream, or one of over "
                               + to_string(limit) + " bytes");
    }

    return Converter::text_of(*content);
}

PersonProtection::PersonProtection(Data ciphertext, Data wrapped_key)
    : m_ciphertext(std::move(ciphertext)), m_wrapped_key(std::move(wrapped_key)) {}

} // namespace bundle
