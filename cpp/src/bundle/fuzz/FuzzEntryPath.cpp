// libFuzzer calls this with inputs it makes up. EntryPath::parse() turns down
// text that is not a path within a directory bundle with
// std::invalid_argument; anything else it does with an input, such as crash,
// hang, or throw something else, is a fault. What it reads, it must keep as
// it was, with no segment that could lead out of the directory.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <string>

#include "bundle/EntryPath.hpp"

using bundle::EntryPath;

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    std::string input(size, '\0');
    std::copy_n(data, size, input.begin());
    std::string text;

    try {
        text = EntryPath::parse(input).to_string();
    } catch (const std::invalid_argument&) {
        return 0;
    }

    if (text != input || EntryPath::parse(text).to_string() != text) {
        std::cerr << "EntryPath did not read back what it wrote: " << text << '\n';
        std::abort();
    }

    // With a separator around it, its first and last segments are found as the
    // rest are.
    const auto enclosed = "/" + text + "/";

    if (enclosed.find("//") != std::string::npos || enclosed.find("/./") != std::string::npos
        || enclosed.find("/../") != std::string::npos) {
        std::cerr << "EntryPath took a segment it must refuse: " << text << '\n';
        std::abort();
    }

    return 0;
}
