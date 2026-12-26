// libFuzzer calls this with inputs it makes up, as responses read one after
// another off a connection. Response::read() turns down a response it cannot
// read with std::invalid_argument, and one larger than its limits with
// io::LimitExceeded, and a connection that ends first leaves it nothing to
// read. Anything else it does with an input, such as crash, hang, or throw
// something else, is a fault. A response it reads is written back out as
// text it reads back as the same response.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>

#include "http/Response.hpp"
#include "http/tests/Fixtures.hpp"
#include "io/MeteredReader.hpp"

namespace {

// Limits small enough for made-up inputs to pass, so that the fuzzer reaches
// the code that turns them down.
constexpr std::size_t small_bytes = 256;
constexpr http::Response::Limits small_limits{small_bytes, small_bytes};

// The next response on the connection, or nothing once it ends or a
// response is turned down, which leaves nothing after it to read.
std::optional<http::Response> next(io::MeteredReader& reader) {
    try {
        return http::Response::read(reader, small_limits);
    } catch (const io::LimitExceeded&) {
        return std::nullopt;
    } catch (const std::invalid_argument&) {
        return std::nullopt;
    }
}

} // namespace

// Each response read takes at least its status line, so the input runs out.
// What one is written as is read back with the default limits, as writing
// may lengthen its lines.
extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    std::string input(size, '\0');
    std::copy_n(data, size, input.begin());
    auto reader = fixtures::connection_of(input);

    while (const auto response = next(reader)) {
        const std::string text = response->to_string();
        auto text_reader = fixtures::connection_of(text);
        const auto reread = http::Response::read(text_reader, http::Response::Limits{});

        if (!reread || reread->to_string() != text) {
            std::cerr << "Response did not read back what it wrote: " << text << '\n';
            std::abort();
        }
    }

    return 0;
}
