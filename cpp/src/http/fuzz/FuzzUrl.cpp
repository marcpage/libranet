// libFuzzer calls this with inputs it makes up. Url::try_parse turns down an
// input that is not a URL by returning nothing; anything else it does with
// an input, such as crash, hang, or throw, is a fault. A URL it parses is
// decoded, and written back out as text it reads back as the same URL.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <string>

#include "http/Url.hpp"

using http::Url;
using std::abort;
using std::cerr;
using std::copy_n;
using std::size_t;
using std::string;
using std::uint8_t;

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    string input(size, '\0');
    copy_n(data, size, input.begin());

    const auto url = Url::try_parse(input);

    if (!url.has_value()) {
        return 0;
    }

    (void)url->username();
    (void)url->password();
    (void)url->path();
    (void)url->fragment();
    (void)url->effective_port();

    const string text = url->to_string();
    const auto reread = Url::try_parse(text);

    if (!reread.has_value() || *reread != *url || reread->to_string() != text) {
        cerr << "Url did not read back what it wrote: " << text << '\n';
        abort();
    }

    return 0;
}
