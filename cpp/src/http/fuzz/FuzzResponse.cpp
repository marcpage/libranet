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

using fixtures::connection_of;
using http::Response;
using io::LimitExceeded;
using io::MeteredReader;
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

// Limits small enough for made-up inputs to pass, so that the fuzzer reaches
// the code that turns them down.
constexpr size_t small_bytes = 256;
constexpr Response::Limits small_limits{small_bytes, small_bytes};

// The next response on the connection, or nothing once it ends or a
// response is turned down, which leaves nothing after it to read.
optional<Response> next(MeteredReader& reader) {
    try {
        return Response::read(reader, small_limits);
    } catch (const LimitExceeded&) {
        return nullopt;
    } catch (const invalid_argument&) {
        return nullopt;
    }
}

} // namespace

// Each response read takes at least its status line, so the input runs out.
// What one is written as is read back with the default limits, as writing
// may lengthen its lines.
extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    string input(size, '\0');
    copy_n(data, size, input.begin());
    auto reader = connection_of(input);

    while (const auto response = next(reader)) {
        const string text = response->to_string();
        auto text_reader = connection_of(text);
        const auto reread = Response::read(text_reader, Response::Limits{});

        if (!reread || reread->to_string() != text) {
            cerr << "Response did not read back what it wrote: " << text << '\n';
            abort();
        }
    }

    return 0;
}
