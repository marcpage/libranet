// libFuzzer calls this with inputs it makes up. Pem::unwrap() turns down text
// that is not PEM with std::invalid_argument; anything else it does with an
// input, such as crash, hang, or throw something else, is a fault. What it
// reads, and whatever bytes are wrapped, it must read back once wrapped.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>

#include "crypto/Pem.hpp"

using crypto::Pem;
using std::abort;
using std::cerr;
using std::copy_n;
using std::invalid_argument;
using std::nullopt;
using std::optional;
using std::size_t;
using std::string;
using std::uint8_t;

namespace {

optional<Pem::Unwrapped> unwrapped(const string& text) {
    try {
        return Pem::unwrap(text);
    } catch (const invalid_argument&) {
        return nullopt;
    }
}

void check(const string& text) {
    const auto read = unwrapped(text);

    if (!read) {
        return;
    }

    const auto again = unwrapped(Pem::wrap(read->label, read->der_bytes));

    if (!again || again->label != read->label || again->der_bytes != read->der_bytes) {
        cerr << "Pem did not read back what it wrote\n";
        abort();
    }
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    string input(size, '\0');
    copy_n(data, size, input.begin());

    // The input is tried as the whole text, as what is between its header and
    // footer, and as the bytes wrapped, since it seldom makes up both lines.
    const string label(Pem::public_key_label);

    check(input);
    check("-----BEGIN " + label + "-----" + input + "-----END " + label + "-----");

    if (!unwrapped(Pem::wrap(label, input))) {
        cerr << "Pem did not read what it wrapped\n";
        abort();
    }

    return 0;
}
