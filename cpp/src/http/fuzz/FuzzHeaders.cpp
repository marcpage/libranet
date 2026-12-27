// libFuzzer calls this with inputs it makes up. Headers::read() turns down a
// line it cannot read with std::invalid_argument, and input that ends before
// the headers do leaves it nothing to read; anything else it does with an
// input, such as crash, hang, or throw something else, is a fault. Headers it
// reads are written back out as text it reads back as the same headers.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>

#include "http/Headers.hpp"
#include "http/tests/Fixtures.hpp"

using fixtures::StringReader;
using http::Headers;
using std::abort;
using std::cerr;
using std::copy_n;
using std::invalid_argument;
using std::optional;
using std::size_t;
using std::string;
using std::uint8_t;

namespace {

// The headers at the start of text, or nothing if it ends first.
optional<Headers> headers_of(const string& text) {
    StringReader reader(text);

    return Headers::read(reader);
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    string input(size, '\0');
    copy_n(data, size, input.begin());
    optional<Headers> headers;

    try {
        headers = headers_of(input);
    } catch (const invalid_argument&) {
        return 0;
    }

    if (!headers) {
        return 0;
    }

    const string text = headers->to_string();
    const auto reread = headers_of(text);

    if (reread != headers || reread->to_string() != text) {
        cerr << "Headers did not read back what they wrote: " << text << '\n';
        abort();
    }

    return 0;
}
