// libFuzzer calls this with inputs it makes up. Protection::parse() turns down
// what is not password-protected, and open() what the password does not open,
// with std::invalid_argument; anything else they do with an input, such as
// crash, hang, or throw something else, is a fault. So is giving anything but
// the JSON that was encrypted, or what a zlib stream that was holds.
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
using storage::Zlib;
using types::Converter;

namespace {

constexpr std::string_view password = "password";

// The one scheme opened, since the other takes too long to try many inputs.
constexpr std::string_view scheme = "PW-SHA256-AES256-CBC";

// Far more than the fuzzer's inputs, of a few KiB, hold.
constexpr std::size_t limit = 1 * types::Megabyte;

// Nothing when what is stored as data is turned down.
std::optional<std::string> opened(const std::string& data) {
    try {
        return Protection::parse(data).open({"", password}, limit);
    } catch (const std::invalid_argument&) {
        // Not protected by the password, as nearly no input is.
        return std::nullopt;
    }
}

void check_parse(const std::string& input) {
    try {
        (void)Protection::parse(input);
    } catch (const std::invalid_argument&) {
        // Not password-protected, as nearly no input is.
        return;
    }
}

// Encrypts input as it is, so that what it decrypts to is the fuzzer's.
void check_open(const std::string& input) {
    const auto hash = crypto::IHasher::Sha256()->digest(Converter::bytes_of(password));
    const auto key =
        IEncryptKey::Aes(hash, IEncryptKey::AesMode::Cbc, IEncryptKey::AesPadding::Pkcs7);
    const auto ciphertext = Converter::text_of(key->encrypt(input, {}));
    const auto content = opened(ciphertext + '\0' + std::string(scheme));

    if (!content || input == *content) {
        return;
    }

    const auto decompressed = Zlib::decompress(Converter::bytes_of(input), limit);

    if (!decompressed || Converter::text_of(*decompressed) != *content) {
        std::cerr << "Protection gave what was not protected\n";
        std::abort();
    }
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    std::string input(size, '\0');
    std::copy_n(data, size, input.begin());

    // The input is tried as what is stored, as a ciphertext, as what follows
    // the scheme in a descriptor, and as what is encrypted, since it seldom
    // makes up all of them at once.
    const std::string block(16, 'a');

    check_parse(input);
    (void)opened(input + '\0' + std::string(scheme));
    (void)opened(block + '\0' + std::string(scheme) + input);
    check_open(input);
    return 0;
}
