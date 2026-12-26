// libFuzzer calls this with inputs it makes up. SeekList::from_body() turns
// down a body that is not a seek list, as JSON or as zlib-compressed JSON,
// with std::invalid_argument; anything else it does with an input, such as
// crash, hang, or throw something else, is a fault. What it reads, it must
// write as a body it reads back as the same list, and writes again the same.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <string>

#include "protocol/SeekList.hpp"
#include "types/Constants.hpp"

using protocol::SeekList;

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    // Far more than the fuzzer's inputs, of a few KiB, hold, but little
    // enough that a list read is never too long to be written whole.
    constexpr std::size_t decompressed_limit = 64 * types::Kilobyte;
    std::string input(size, '\0');
    std::copy_n(data, size, input.begin());
    SeekList list;

    try {
        list = SeekList::from_body(input, decompressed_limit);
    } catch (const std::invalid_argument&) {
        return 0;
    }

    const auto body = list.body();
    const auto reread = SeekList::from_body(body.text, decompressed_limit);

    if (reread != list || reread.body().text != body.text) {
        std::cerr << "SeekList did not read back what it wrote, of " << body.text.size()
                  << " bytes\n";
        std::abort();
    }

    return 0;
}
