// libFuzzer calls this with inputs it makes up. BuildRecord::parse() turns
// down text that is not a build record with std::invalid_argument; anything
// else it does with an input, such as crash, hang, or throw something else, is
// a fault. What it reads, it must write as text it reads back as the same
// record.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>

#include "backup/BuildRecord.hpp"

using backup::BuildRecord;
using std::abort;
using std::cerr;
using std::copy_n;
using std::invalid_argument;
using std::nullopt;
using std::optional;
using std::size_t;
using std::string;
using std::uint8_t;

namespace {

optional<BuildRecord> record_in(const string& text) {
    try {
        return BuildRecord::parse(text);
    } catch (const invalid_argument&) {
        return nullopt;
    }
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    string input(size, '\0');
    copy_n(data, size, input.begin());
    const auto read = record_in(input);

    if (!read) {
        return 0;
    }

    const auto text = read->to_json().to_file_text();
    const auto again = record_in(text);

    if (!again || again->to_json().to_file_text() != text) {
        cerr << "BuildRecord did not read back what it wrote: " << text << '\n';
        abort();
    }

    return 0;
}
