// libFuzzer calls this with inputs it makes up. PartPath::parse() turns down
// text that does not name a part with its key, and open() a ciphertext that
// does not hold what the key names, with std::invalid_argument; anything else
// they do with an input, such as crash, hang, or throw something else, is a
// fault. What parse() reads, it must write as text it reads back the same.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <string>

#include "bundle/PartPath.hpp"
#include "types/Constants.hpp"
#include "types/Converter.hpp"

using bundle::PartPath;

namespace {

// Hex digits enough for a SHA-256 hash, or a key.
constexpr std::size_t digest_digits = 64;

void check_parse(const std::string& input) {
    std::string text;

    try {
        text = PartPath::parse(input).to_string();
    } catch (const std::invalid_argument&) {
        return;
    }

    if (PartPath::parse(text).to_string() != text) {
        std::cerr << "PartPath did not read back what it wrote: " << text << '\n';
        std::abort();
    }
}

void check_open(const PartPath& path, const std::string& input) {
    // Far more than the fuzzer's inputs, of a few KiB, hold.
    constexpr std::size_t limit = 1 * types::Megabyte;

    try {
        (void)path.open(types::Converter::bytes_of(input), limit);
    } catch (const std::invalid_argument&) {
        // Not a ciphertext of the part, as nearly no input is.
        return;
    }
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    std::string input(size, '\0');
    std::copy_n(data, size, input.begin());

    // The input is tried as a whole path, and as the cipher alone of one that
    // is otherwise right, since it seldom makes up a hash and a key.
    const std::string digest(digest_digits, 'a');
    const auto start = "sha256/" + digest + "/";

    check_parse(input);
    check_parse(start + input + "/" + digest);
    check_open(PartPath::parse(start + "AES256-CBC/" + digest), input);
    return 0;
}
