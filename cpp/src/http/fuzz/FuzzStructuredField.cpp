// libFuzzer calls this with inputs it makes up. StructuredField::parse()
// turns down text it cannot read with std::invalid_argument; anything else it
// does with an input, such as crash, hang, or throw something else, is a
// fault. What it reads, it must write as text it reads back as the same
// dictionary.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <string>

#include "http/StructuredField.hpp"

using http::StructuredField;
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
    StructuredField field;

    try {
        field = StructuredField::parse(input);
    } catch (const invalid_argument&) {
        return 0;
    }

    const string text = field.to_string();
    const auto reread = StructuredField::parse(text);

    if (reread != field || reread.to_string() != text) {
        cerr << "StructuredField did not read back what it wrote: " << text << '\n';
        abort();
    }

    return 0;
}
