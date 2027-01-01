#include "Protection.hpp"

#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <openssl/crypto.h>

#include "PartPath.hpp"
#include "crypto/IEncryptKey.hpp"
#include "crypto/IHasher.hpp"
#include "crypto/IPasswordHasher.hpp"
#include "logger/Logger.hpp"
#include "storage/Zlib.hpp"
#include "types/Converter.hpp"
#include "types/Json.hpp"
#include "unicode/Nfc.hpp"

using bundle::PartPath;
using bundle::Protection;
using crypto::IEncryptKey;
using crypto::IHasher;
using crypto::IPasswordHasher;
using std::byte;
using std::invalid_argument;
using std::logic_error;
using std::runtime_error;
using std::size_t;
using std::string;
using std::string_view;
using std::to_string;
using std::uint32_t;
using storage::Zlib;
using types::Converter;
using types::Json;
using unicode::Nfc;

namespace {

using Data = std::vector<byte>;
using Credentials = Protection::Credentials;
using Derivation = Protection::Derivation;

// Between the ciphertext and its descriptor, and between that and the nonce of
// a drop. No descriptor or nonce holds one (BundleSpecification §6.1, §6.4).
constexpr char separator = '\0';

// How every descriptor starts, whatever scheme it names; the schemes read; and
// what comes before an IV named after one (BundleSpecification §6.1).
constexpr string_view descriptor_prefix = "PW-";
constexpr string_view sha256_scheme = "PW-SHA256-AES256-CBC";
constexpr string_view argon2id_scheme = "PW-ARGON2ID-AES256-CBC";
constexpr auto initialization_vector_prefix = PartPath::initialization_vector_prefix;

// An AES block, and so an IV; and an AES-256 key.
constexpr auto block_size = IEncryptKey::aes_block_size;
constexpr auto key_size = IEncryptKey::aes_256_key_size;

// Wipes a password, or a key, from memory as it goes out of scope.
template<typename Bytes>
class Wiper {
public:
    explicit Wiper(Bytes& secret) noexcept
        : m_secret(&secret) {}
    ~Wiper() { OPENSSL_cleanse(m_secret->data(), m_secret->size()); }

    Wiper(const Wiper&) = delete;
    Wiper& operator=(const Wiper&) = delete;
    Wiper(Wiper&&) = delete;
    Wiper& operator=(Wiper&&) = delete;

private:
    Bytes* m_secret;
};

// MARK: Descriptors

bool is_descriptor(string_view text) {
    return text.substr(0, descriptor_prefix.size()) == descriptor_prefix;
}

// data without the nonce of a drop, when it ends in one: when what follows its
// last NUL is no descriptor, as Bundle tells one too.
string_view without_nonce(string_view data) {
    const auto last = data.rfind(separator);

    if (string_view::npos == last || is_descriptor(data.substr(last + 1))) {
        return data;
    }

    return data.substr(0, last);
}

// Throws invalid_argument for a scheme the node does not know. It is not
// shown, since it may be any bytes.
Derivation derivation_of(string_view scheme) {
    if (sha256_scheme == scheme) {
        return Derivation::Sha256;
    }

    if (argon2id_scheme == scheme) {
        return Derivation::Argon2id;
    }

    throw invalid_argument("A bundle's password protection must be " + string(sha256_scheme)
                           + " or " + string(argon2id_scheme));
}

// The IV that option, "-IV:" and its hex, names, or all zeros when there is
// no option. Throws invalid_argument for hex that is not an IV's.
Data initialization_vector_of(string_view option) {
    if (option.empty()) {
        return Data(block_size);
    }

    return Converter::bytes_of_hex(option.substr(initialization_vector_prefix.size()), block_size,
                                   "A password-protected bundle's IV");
}

// MARK: Keys

// One SHA-256 of the password's bytes, as they are (BundleSpecification §6.2).
Data sha256_key(const Credentials& credentials) {
    const auto hasher = IHasher::Sha256();

    hasher->update(credentials.password);
    return hasher->digest();
}

// BundleSpecification §6.2.1. Throws invalid_argument for a username or
// password that is not UTF-8.
Data argon2id_key(const Credentials& credentials) {
    // RFC 9106 §4's second recommended setting.
    constexpr uint32_t memory_kib = 65'536;
    constexpr uint32_t passes = 3;
    constexpr uint32_t lanes = 4;
    constexpr string_view salt_prefix = "libranet-user:";

    const auto salted = string(salt_prefix) + Nfc::normalize(credentials.username);
    const auto salt = IHasher::Sha256()->digest(Converter::bytes_of(salted));
    auto password = Nfc::normalize(credentials.password);
    const Wiper wiper(password);

    return IPasswordHasher::Argon2id(memory_kib, passes, lanes, salt.size(), key_size)
        ->derive_key(password, salt);
}

Data key_of(Derivation derivation, const Credentials& credentials) {
    switch (derivation) {
        case Derivation::Sha256: return sha256_key(credentials);
        case Derivation::Argon2id: return argon2id_key(credentials);
    }

    throw logic_error("A key cannot be derived in an unknown way");
}

// MARK: Contents

// The one cipher that every scheme read or written names.
IEncryptKey::Ptr cipher_under(const Data& key) {
    return IEncryptKey::Aes(key, IEncryptKey::AesMode::Cbc, IEncryptKey::AesPadding::Pkcs7);
}

// Throws invalid_argument when key does not decrypt ciphertext to what is
// padded as it should be, as nearly no wrong key does.
string decrypted(const Data& ciphertext, const Data& key, const Data& initialization_vector) {
    try {
        return cipher_under(key)->decrypt(ciphertext, initialization_vector);
    } catch (const runtime_error& error) {
        lDebug << "Could not decrypt a protected bundle:" << error.what();
        throw invalid_argument("The username or password does not open the bundle");
    }
}

bool is_json(string_view text) {
    if (!Converter::is_utf8(text)) {
        return false;
    }

    try {
        (void)Json::parse(text);
    } catch (const invalid_argument& error) {
        // Not JSON, as a zlib stream is not.
        lDebug << "A protected bundle's content is not JSON:" << error.what();
        return false;
    }

    return true;
}

} // namespace

namespace bundle {

string Protection::protect(string_view content, string_view password) {
    auto key = sha256_key({"", password});
    const Wiper wiper(key);
    // At a level that never changes, or the same content would not encrypt to
    // the same bytes.
    const auto compressed = Zlib::compress(Converter::bytes_of(content), Zlib::max_level);
    const auto ciphertext =
        cipher_under(key)->encrypt(Converter::text_of(compressed), Data(block_size));

    return Converter::text_of(ciphertext) + separator + string(sha256_scheme);
}

Protection Protection::parse(string_view data) {
    const auto content = without_nonce(data);
    const auto end = content.rfind(separator);

    if (string_view::npos == end || !is_descriptor(content.substr(end + 1))) {
        throw invalid_argument("A password-protected bundle must end in a NUL and a descriptor");
    }

    const auto descriptor = content.substr(end + 1);
    const auto scheme = descriptor.substr(0, descriptor.find(initialization_vector_prefix));
    const auto derivation = derivation_of(scheme);
    auto initialization_vector = initialization_vector_of(descriptor.substr(scheme.size()));

    // Checked here, so that no key is derived for what none can decrypt.
    if (0 == end || end % block_size != 0) {
        throw invalid_argument("What a password-protected bundle holds must be whole AES blocks");
    }

    return Protection(derivation, std::move(initialization_vector),
                      Converter::bytes_of(content.substr(0, end)));
}

string Protection::open(const Credentials& credentials, size_t limit) const {
    auto key = key_of(m_derivation, credentials);
    const Wiper wiper(key);
    auto content = decrypted(m_ciphertext, key, m_initialization_vector);

    // Read as it is from an encoder that did not compress it
    // (BundleSpecification §6.5).
    if (is_json(content)) {
        return content;
    }

    const auto decompressed = Zlib::decompress(Converter::bytes_of(content), limit);

    if (!decompressed) {
        throw invalid_argument("The username or password does not open the bundle, or it holds "
                               "over "
                               + to_string(limit) + " bytes");
    }

    return Converter::text_of(*decompressed);
}

Protection::Protection(Derivation derivation, Data initialization_vector, Data ciphertext)
    : m_derivation(derivation)
    , m_initialization_vector(std::move(initialization_vector))
    , m_ciphertext(std::move(ciphertext)) {}

} // namespace bundle
