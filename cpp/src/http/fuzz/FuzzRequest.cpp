// libFuzzer calls this with inputs it makes up, as requests read one after
// another off a connection. Request::read() turns down a request it cannot
// read, or one larger than its limits, with Request::Refused, and a
// connection that ends first leaves it nothing to read. Anything else it does
// with an input, such as crash, hang, or throw something else, is a fault. A
// request it reads is written back out as text it reads back as the same
// request.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <optional>
#include <string>

#include "http/Request.hpp"
#include "http/tests/Fixtures.hpp"
#include "io/MeteredReader.hpp"

namespace {

// Limits small enough for made-up inputs to pass, so that the fuzzer reaches
// the code that turns them down.
constexpr std::size_t small_bytes = 256;
constexpr http::Request::Limits small_limits{small_bytes, small_bytes};

// The next request on the connection, or nothing once it ends or a request
// is turned down, which leaves nothing after it to read.
std::optional<http::Request> next(io::MeteredReader& reader) {
    try {
        return http::Request::read(reader, small_limits);
    } catch (const http::Request::Refused&) {
        return std::nullopt;
    }
}

} // namespace

// Each request read takes at least its line, so the input runs out. What one
// is written as is read back with the default limits, as writing may
// lengthen its lines.
extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    std::string input(size, '\0');
    std::copy_n(data, size, input.begin());
    auto reader = fixtures::connection_of(input);

    while (const auto request = next(reader)) {
        const std::string text = request->to_string();
        auto text_reader = fixtures::connection_of(text);
        const auto reread = http::Request::read(text_reader, http::Request::Limits{});

        if (!reread || reread->to_string() != text) {
            std::cerr << "Request did not read back what it wrote: " << text << '\n';
            std::abort();
        }
    }

    return 0;
}
