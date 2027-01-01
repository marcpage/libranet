// libFuzzer calls this with inputs it makes up. Protection::parse() turns down
// what is not password-protected, and open() what the password does not open,
// with std::invalid_argument; anything else they do with an input, such as
// crash, hang, or throw something else, is a fault. So is giving anything but
// the JSON that was encrypted, or what a zlib stream that was holds, or not
// opening what protect() gives.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

#include "bundle/Protection.hpp"
#include "crypto/IEncryptKey.hpp"
#include "crypto/IHasher.hpp"
#include "storage/Zlib.hpp"
#include "types/Constants.hpp"
#include "types/Converter.hpp"

using bundle::Protection;
using crypto::IEncryptKey;
using crypto::IHasher;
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

constexpr string_view password = "password";

// The one scheme opened, since the other takes too long to try many inputs.
constexpr string_view scheme = "PW-SHA256-AES256-CBC";
constexpr string_view slow_scheme = "PW-ARGON2ID-AES256-CBC";

// Far more than the fuzzer's inputs, of a few KiB, hold.
constexpr size_t limit = 1 * Megabyte;

// Nothing when what is stored as data is turned down, or when a descriptor
// the fuzzer made up in it may name slow_scheme.
optional<string> opened(const string& data) {
    if (string::npos != data.find('\0' + string(slow_scheme))) {
        return nullopt;
    }

    try {
        return Protection::parse(data).open({"", password}, limit);
    } catch (const invalid_argument&) {
        // Not protected by the password, as nearly no input is.
        return nullopt;
    }
}

void check_parse(const string& input) {
    try {
        (void)Protection::parse(input);
    } catch (const invalid_argument&) {
        // Not password-protected, as nearly no input is.
        return;
    }
}

// Encrypts input as it is, so that what it decrypts to is the fuzzer's.
void check_open(const string& input) {
    const auto hash = IHasher::Sha256()->digest(Converter::bytes_of(password));
    const auto key =
        IEncryptKey::Aes(hash, IEncryptKey::AesMode::Cbc, IEncryptKey::AesPadding::Pkcs7);
    const auto ciphertext = Converter::text_of(key->encrypt(input, {}));
    const auto content = opened(ciphertext + '\0' + string(scheme));

    if (!content || input == *content) {
        return;
    }

    const auto decompressed = Zlib::decompress(Converter::bytes_of(input), limit);

    if (!decompressed || Converter::text_of(*decompressed) != *content) {
        cerr << "Protection gave what was not protected\n";
        abort();
    }
}

void check_protect(const string& input) {
    const auto content = opened(Protection::protect(input, password));

    if (!content || input != *content) {
        cerr << "Protection did not open what it protected\n";
        abort();
    }
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    string input(size, '\0');
    copy_n(data, size, input.begin());

    // The input is tried as what is stored, as a ciphertext, as what follows
    // the scheme in a descriptor, and as what is encrypted, since it seldom
    // makes up all of them at once.
    const string block(16, 'a');

    check_parse(input);
    (void)opened(input + '\0' + string(scheme));
    (void)opened(block + '\0' + string(scheme) + input);
    check_open(input);
    check_protect(input);
    return 0;
}
