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
using std::abort;
using std::cerr;
using std::copy_n;
using std::invalid_argument;
using std::size_t;
using std::string;
using std::uint8_t;
using types::Converter;
using types::Megabyte;

namespace {

// Hex digits enough for a SHA-256 hash, or a key.
constexpr size_t digest_digits = 64;

void check_parse(const string& input) {
    string text;

    try {
        text = PartPath::parse(input).to_string();
    } catch (const invalid_argument&) {
        return;
    }

    if (PartPath::parse(text).to_string() != text) {
        cerr << "PartPath did not read back what it wrote: " << text << '\n';
        abort();
    }
}

void check_open(const PartPath& path, const string& input) {
    // Far more than the fuzzer's inputs, of a few KiB, hold.
    constexpr size_t limit = 1 * Megabyte;

    try {
        (void)path.open(Converter::bytes_of(input), limit);
    } catch (const invalid_argument&) {
        // Not a ciphertext of the part, as nearly no input is.
        return;
    }
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    string input(size, '\0');
    copy_n(data, size, input.begin());

    // The input is tried as a whole path, and as the cipher alone of one that
    // is otherwise right, since it seldom makes up a hash and a key.
    const string digest(digest_digits, 'a');
    const auto start = "sha256/" + digest + "/";

    check_parse(input);
    check_parse(start + input + "/" + digest);
    check_open(PartPath::parse(start + "AES256-CBC/" + digest), input);
    return 0;
}
