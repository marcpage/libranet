// libFuzzer calls this with inputs it makes up. Zlib::decompress() turns
// down an input that is not one complete zlib stream, or holds more than its
// limit, with an empty optional; anything else it does with an input, such
// as crash, hang, or throw, is a fault. What it reads, compressed again, it
// must read back as the same content.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <iterator>

#include "storage/Zlib.hpp"
#include "types/Constants.hpp"

using std::abort;
using std::cerr;
using std::next;
using std::ptrdiff_t;
using std::size_t;
using std::transform;
using std::uint8_t;
using storage::Zlib;
using types::Megabyte;

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    // Far more than what the fuzzer's inputs, of a few KiB, hold, but little
    // enough that a stream that expands far does not take its memory.
    constexpr size_t limit = 1 * Megabyte;
    Zlib::Data input(size);
    transform(data, next(data, static_cast<ptrdiff_t>(size)), input.begin(),
              [](uint8_t byte) { return static_cast<std::byte>(byte); });

    const auto content = Zlib::decompress(input, limit);

    if (!content) {
        return 0;
    }

    if (Zlib::decompress(Zlib::compress(*content, Zlib::max_level), limit) != content) {
        cerr << "Zlib did not read back what it compressed, of " << content->size()
             << " bytes\n";
        abort();
    }

    return 0;
}
