// libFuzzer calls this with inputs it makes up. LocalPath::parse() turns down
// text that is not an absolute path on this machine with
// std::invalid_argument; anything else it does with an input, such as crash,
// hang, or throw something else, is a fault. What it writes, it must read
// back as it was, with nothing redundant, and no segment that could lead out
// of the directory before it.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <string>

#include "protocol/LocalPath.hpp"

using protocol::LocalPath;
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
        text = LocalPath::parse(input).to_string();
    } catch (const invalid_argument&) {
        return 0;
    }

    if (LocalPath::parse(text).to_string() != text) {
        cerr << "LocalPath did not read back what it wrote: " << text << '\n';
        abort();
    }

    // With a separator after it, its last segment is found as the rest are.
    const auto closed = "/" == text ? text : text + "/";

    if ('/' != closed.front() || closed.find("//") != string::npos
        || closed.find("/./") != string::npos || closed.find("/../") != string::npos) {
        cerr << "LocalPath kept what it must not: " << text << '\n';
        abort();
    }

    return 0;
}
