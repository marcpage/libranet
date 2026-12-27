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
using std::abort;
using std::cerr;
using std::copy_n;
using std::invalid_argument;
using std::size_t;
using std::string;
using std::uint8_t;

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    string input(size, '\0');
    copy_n(data, size, input.begin());
    string text;

    try {
        text = EntryPath::parse(input).to_string();
    } catch (const invalid_argument&) {
        return 0;
    }

    if (text != input || EntryPath::parse(text).to_string() != text) {
        cerr << "EntryPath did not read back what it wrote: " << text << '\n';
        abort();
    }

    // With a separator around it, its first and last segments are found as the
    // rest are.
    const auto enclosed = "/" + text + "/";

    if (enclosed.find("//") != string::npos || enclosed.find("/./") != string::npos
        || enclosed.find("/../") != string::npos) {
        cerr << "EntryPath took a segment it must refuse: " << text << '\n';
        abort();
    }

    return 0;
}
