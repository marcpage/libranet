// libFuzzer calls this with inputs it makes up. Integer turns down text
// that is not a number with std::invalid_argument; anything else it does
// with an input, such as crash, hang, or throw something else, is a fault.
// What it reads, it must write as text it reads back as the same number.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <string>

#include "types/Integer.hpp"

using std::abort;
using std::cerr;
using std::copy_n;
using std::invalid_argument;
using std::size_t;
using std::string;
using std::uint8_t;
using types::Integer;

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    string input(size, '\0');
    copy_n(data, size, input.begin());
    Integer value;

    try {
        value = Integer::parse(input);
    } catch (const invalid_argument&) {
        return 0;
    }

    const string text = value.to_string();
    const auto reread = Integer::parse(text);

    if (reread != value || reread.to_string() != text) {
        cerr << "Integer did not read back what it wrote: " << text << '\n';
        abort();
    }

    return 0;
}
