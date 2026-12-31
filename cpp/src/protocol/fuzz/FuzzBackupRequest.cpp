// libFuzzer calls this with inputs it makes up. BackupRequest::parse() turns
// down text that is not a request to back a folder up with
// std::invalid_argument; anything else it does with an input, such as crash,
// hang, or throw something else, is a fault. What it reads, it must write as
// text it reads back as the same request.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <string>

#include "protocol/BackupRequest.hpp"

using protocol::BackupRequest;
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
        text = BackupRequest::parse(input).to_string();
    } catch (const invalid_argument&) {
        return 0;
    }

    if (BackupRequest::parse(text).to_string() != text) {
        cerr << "BackupRequest did not read back what it wrote: " << text << '\n';
        abort();
    }

    return 0;
}
