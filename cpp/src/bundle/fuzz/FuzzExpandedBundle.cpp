// libFuzzer calls this with inputs it makes up. ExpandedBundle::from_json()
// turns down JSON that is not a bundle kept expanded with
// std::invalid_argument; anything else it does with an input, such as crash,
// hang, or throw something else, is a fault. What it reads, it must write as
// JSON it reads back as the same bundle.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>

#include "bundle/ExpandedBundle.hpp"
#include "types/Json.hpp"

using bundle::ExpandedBundle;
using std::abort;
using std::cerr;
using std::copy_n;
using std::invalid_argument;
using std::nullopt;
using std::optional;
using std::size_t;
using std::string;
using std::uint8_t;
using types::Json;

namespace {

constexpr size_t hash_digits = 64;

optional<ExpandedBundle> bundle_in(const string& text) {
    try {
        return ExpandedBundle::from_json(Json::parse_utf8(text, "A bundle kept expanded"));
    } catch (const invalid_argument&) {
        return nullopt;
    }
}

void check(const string& input) {
    const auto read = bundle_in(input);

    if (!read) {
        return;
    }

    const auto text = read->to_json().to_ascii_string();
    const auto again = bundle_in(text);

    if (!again || again->to_json().to_ascii_string() != text) {
        cerr << "ExpandedBundle did not read back what it wrote: " << text << '\n';
        abort();
    }
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    string input(size, '\0');
    copy_n(data, size, input.begin());

    // The input is tried as the whole text, as the entries, and as the members
    // beside them, since it seldom makes up the bundle's name.
    const auto name = R"({"bundle":"sha256/)" + string(hash_digits, 'a') + '"';

    check(input);
    check(name + R"(,"beneath":[],"contents":{)" + input + "}}");
    check(name + R"(,"contents":{},)" + input + '}');
    return 0;
}
