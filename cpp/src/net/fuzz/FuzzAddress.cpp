// libFuzzer calls this with inputs it makes up. Address::parse turns down
// an input that is not a host and port with std::invalid_argument;
// anything else it does with an input, such as crash, hang, or throw
// something else, is a fault. What it parses, it must write as text it reads
// back as the same host and port. It is never resolved: that would use the
// network.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>

#include "net/Address.hpp"

using net::Address;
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
    optional<Address> address;

    try {
        address = Address::parse(input);
    } catch (const invalid_argument&) {
        return 0;
    }

    const string text = address->to_string();
    const Address reread = Address::parse(text);

    if (reread.host() != address->host() || reread.port() != address->port()
        || reread.to_string() != text) {
        cerr << "Address did not read back what it wrote: " << text << '\n';
        abort();
    }

    return 0;
}
