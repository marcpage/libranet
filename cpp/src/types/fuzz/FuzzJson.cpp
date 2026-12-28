// libFuzzer calls this with inputs it makes up. Json::parse turns down an
// input it cannot parse with std::invalid_argument; anything else it does
// with an input, such as crash, hang, or throw something else, is a fault.
// What it parses, it must write in a form it reads back as the same value,
// both compact and indented, and, when its strings are UTF-8, in ASCII.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <initializer_list>
#include <iostream>
#include <stdexcept>
#include <string>

#include "types/Converter.hpp"
#include "types/Json.hpp"

using std::abort;
using std::cerr;
using std::copy_n;
using std::invalid_argument;
using std::size_t;
using std::string;
using std::uint8_t;
using types::Converter;
using types::Json;

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    string input(size, '\0');
    copy_n(data, size, input.begin());
    Json value;

    try {
        value = Json::parse(input);
    } catch (const invalid_argument&) {
        return 0;
    }

    constexpr int compact = -1;
    constexpr int indented = 2;

    for (const int indent : {compact, indented}) {
        const string text = value.to_string(indent);
        const Json reread = Json::parse(text);

        if (reread != value || reread.to_string(indent) != text) {
            cerr << "Json did not read back what it wrote: " << text << '\n';
            abort();
        }

        if (Converter::is_utf8(text)
            && Json::parse(value.to_ascii_string(indent)) != value) {
            cerr << "Json did not read back what it wrote in ASCII: " << text << '\n';
            abort();
        }
    }

    return 0;
}
