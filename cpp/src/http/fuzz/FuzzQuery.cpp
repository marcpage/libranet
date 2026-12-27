// libFuzzer calls this with inputs it makes up. Query::parse takes any
// text, so anything it does with an input other than return, such as crash,
// hang, or throw, is a fault. The query is written back out as text it reads
// back as the same query.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <string>

#include "http/Query.hpp"

using http::Query;
using std::abort;
using std::cerr;
using std::copy_n;
using std::size_t;
using std::string;
using std::uint8_t;

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    string input(size, '\0');
    copy_n(data, size, input.begin());

    // Read back as a URL carries it, after its '?', which Query::parse
    // drops: a query that itself starts with '?' keeps it that way.
    const string text = Query::parse(input).to_string();
    const string rewritten = Query::parse("?" + text).to_string();

    if (rewritten != text) {
        cerr << "Query did not read back what it wrote: " << text << '\n';
        abort();
    }

    return 0;
}
