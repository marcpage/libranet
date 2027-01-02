// libFuzzer calls this with inputs it makes up. PersonProtection::parse()
// turns down what is not encrypted for a person with std::invalid_argument,
// and open() what is damaged likewise, or with PersonProtection::WrongKey what
// the key does not open; anything else they do with an input, such as crash,
// hang, or throw something else, is a fault. So is giving anything but what
// the zlib stream that was encrypted holds, or not opening what protect()
// gives.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

#include "bundle/PersonProtection.hpp"
#include "crypto/IEncryptKey.hpp"
#include "crypto/IMultiKey.hpp"
#include "storage/Zlib.hpp"
#include "types/Constants.hpp"
#include "types/Converter.hpp"

using bundle::PersonProtection;
using crypto::IEncryptKey;
using crypto::IMultiKey;
using std::abort;
using std::cerr;
using std::copy_n;
using std::invalid_argument;
using std::nullopt;
using std::optional;
using std::size_t;
using std::string;
using std::string_view;
using std::uint8_t;
using storage::Zlib;
using types::Converter;
using types::Megabyte;

namespace {

constexpr string_view descriptor_start = "PK-RSAOAEP256-AES256-CBC-KEY:";

// Far more than the fuzzer's inputs, of a few KiB, hold.
constexpr size_t limit = 1 * Megabyte;

// Made once, since making one takes far longer than an input does.
const IEncryptKey& person_key() {
    constexpr size_t bits = 2'048;
    static const auto key = IMultiKey::Rsa(bits)->RsaOaepSha256();

    return *key;
}

// Nothing when what is stored as data is turned down.
optional<string> opened(const string& data) {
    try {
        return PersonProtection::parse(data).open(person_key(), limit);
    } catch (const invalid_argument&) {
        // Not encrypted for a person, as nearly no input is, or damaged.
        return nullopt;
    } catch (const PersonProtection::WrongKey&) {
        // Carrying no key for this person, as no input the fuzzer makes does.
        return nullopt;
    }
}

// Encrypts input as it is, so that what it decrypts to is the fuzzer's.
void check_open(const string& input) {
    const string key(IEncryptKey::aes_256_key_size, 'k');
    static const auto descriptor =
        string(descriptor_start) + Converter::hex_of(person_key().encrypt(key, {}));
    const auto cipher = IEncryptKey::Aes(Converter::bytes_of(key), IEncryptKey::AesMode::Cbc,
                                         IEncryptKey::AesPadding::Pkcs7);
    const auto ciphertext = Converter::text_of(cipher->encrypt(input, {}));
    const auto content = opened(ciphertext + '\0' + descriptor);
    const auto decompressed = Zlib::decompress(Converter::bytes_of(input), limit);

    if (content.has_value() != decompressed.has_value()
        || (content && Converter::text_of(*decompressed) != *content)) {
        cerr << "PersonProtection did not give what was encrypted\n";
        abort();
    }
}

void check_protect(const string& input) {
    const auto content = opened(PersonProtection::protect(input, person_key()));

    if (!content || input != *content) {
        cerr << "PersonProtection did not open what it protected\n";
        abort();
    }
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    string input(size, '\0');
    copy_n(data, size, input.begin());

    // The input is tried as what is stored, as the key a descriptor carries,
    // and as what is encrypted, since it seldom makes up all of them at once.
    const string block(IEncryptKey::aes_block_size, 'a');

    (void)opened(input);
    (void)opened(block + '\0' + string(descriptor_start) + input);
    check_open(input);
    check_protect(input);
    return 0;
}
