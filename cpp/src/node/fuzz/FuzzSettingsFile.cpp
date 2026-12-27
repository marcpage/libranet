// libFuzzer calls this with inputs it makes up. SettingsFile::parse() turns
// down text it cannot read with std::invalid_argument; anything else it does
// with an input, such as crash, hang, or throw something else, is a fault.
// What it reads, it must write as text it reads back as the same settings.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <string>

#include "node/SettingsFile.hpp"

using node::SettingsFile;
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
    SettingsFile settings;

    try {
        settings = SettingsFile::parse(input);
    } catch (const invalid_argument&) {
        return 0;
    }

    const string text = settings.to_string();
    const auto reread = SettingsFile::parse(text);

    if (reread != settings || reread.to_string() != text) {
        cerr << "SettingsFile did not read back what it wrote: " << text << '\n';
        abort();
    }

    return 0;
}
