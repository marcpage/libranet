// libFuzzer calls this with inputs it makes up. Username::parse() turns down
// text that is not a username with std::invalid_argument; anything else it does
// with an input, such as crash, hang, or throw something else, is a fault. A
// username it reads, it must read back as the same one.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>

#include "people/Username.hpp"

using people::Username;
using std::abort;
using std::cerr;
using std::copy_n;
using std::invalid_argument;
using std::optional;
using std::size_t;
using std::string;
using std::uint8_t;

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    string input(size, '\0');
    copy_n(data, size, input.begin());
    optional<Username> username;

    try {
        username = Username::parse(input);
    } catch (const invalid_argument&) {
        return 0;
    }

    if (Username::parse(username->to_string()).to_string() != username->to_string()) {
        cerr << "Username did not read back what it read: " << username->to_string() << '\n';
        abort();
    }

    return 0;
}
