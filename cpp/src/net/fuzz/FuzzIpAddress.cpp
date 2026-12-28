// libFuzzer calls this with inputs it makes up. IpAddress::try_parse() turns
// down text that names no IP address with an empty optional; anything else it
// does with an input, such as crash, hang, or throw, is a fault. What it
// reads, it must write as text it reads back as the same address.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <string>

#include "net/IpAddress.hpp"

using net::IpAddress;
using std::abort;
using std::cerr;
using std::copy_n;
using std::size_t;
using std::string;
using std::uint8_t;

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    string input(size, '\0');
    copy_n(data, size, input.begin());

    const auto address = IpAddress::try_parse(input);

    if (!address) {
        return 0;
    }

    const auto text = address->to_string();
    const auto reread = IpAddress::try_parse(text);

    if (!reread || reread->to_string() != text || reread->url_host() != address->url_host()
        || reread->is_loopback() != address->is_loopback()) {
        cerr << "IpAddress did not read back what it wrote: " << text << '\n';
        abort();
    }

    return 0;
}
