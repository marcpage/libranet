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

namespace {

// The headers at the start of text, or nothing if it ends first.
std::optional<http::Headers> headers_of(const std::string& text) {
    fixtures::StringReader reader(text);

    return http::Headers::read(reader);
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    std::string input(size, '\0');
    std::copy_n(data, size, input.begin());
    std::optional<http::Headers> headers;

    try {
        headers = headers_of(input);
    } catch (const std::invalid_argument&) {
        return 0;
    }

    if (!headers) {
        return 0;
    }

    const std::string text = headers->to_string();
    const auto reread = headers_of(text);

    if (reread != headers || reread->to_string() != text) {
        std::cerr << "Headers did not read back what they wrote: " << text << '\n';
        std::abort();
    }

    return 0;
}
