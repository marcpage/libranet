// libFuzzer calls this with inputs it makes up. Bundle::parse() turns down
// what is not a bundle with std::invalid_argument; anything else it does with
// an input, such as crash, hang, or throw something else, is a fault. A
// file's sizes, where it takes them, must be as many as its parts, and add up
// to the size its metadata gives, and its content type must be fit to send in
// a header. What it reads, unless it is signed or password-protected, it must
// write as text it reads back as the same bundle.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <numeric>
#include <optional>
#include <stdexcept>
#include <string>
#include <variant>

#include "bundle/Bundle.hpp"

using bundle::Bundle;
using std::abort;
using std::accumulate;
using std::all_of;
using std::cerr;
using std::copy_n;
using std::get;
using std::get_if;
using std::holds_alternative;
using std::invalid_argument;
using std::optional;
using std::size_t;
using std::string;
using std::uint64_t;
using std::uint8_t;

namespace {

void check(bool holds, const string& fault) {
    if (!holds) {
        cerr << fault << '\n';
        abort();
    }
}

bool is_printable(const string& text) {
    return all_of(text.begin(), text.end(),
                  [](char character) { return character >= ' ' && character <= '~'; });
}

void check_file(const Bundle::File& file) {
    const auto& metadata = file.metadata();

    if (file.sizes()) {
        const auto& sizes = *file.sizes();
        const auto total = accumulate(sizes.begin(), sizes.end(), uint64_t{0});

        check(sizes.size() == file.parts().size(), "Bundle took sizes not as many as the parts");
        check(!metadata.size || total == *metadata.size,
              "Bundle took sizes that do not add up to the file's");
    }

    check(!metadata.content_type || is_printable(*metadata.content_type),
          "Bundle took a content type that cannot be sent in a header");
}

void check_directory(const Bundle::Directory& directory) {
    for (const auto& [path, entry] : directory.entries) {
        const auto* file = entry ? get_if<Bundle::File>(&*entry) : nullptr;

        if (nullptr != file) {
            check_file(*file);
        }
    }
}

void check_rewriting(const Bundle& read) {
    const auto text = read.to_json().to_ascii_string();
    const auto again = Bundle::parse(text);
    const auto* const directory = get_if<Bundle::Directory>(&read.contents());

    check(again.to_json().to_ascii_string() == text,
          "Bundle did not read back what it wrote: " + text);
    check(nullptr == directory
              || get<Bundle::Directory>(again.contents()).entries == directory->entries,
          "Bundle read back other entries than it wrote: " + text);
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    string input(size, '\0');
    copy_n(data, size, input.begin());
    optional<Bundle> read;

    try {
        read = Bundle::parse(input);
    } catch (const invalid_argument&) {
        return 0;
    }

    if (const auto* file = get_if<Bundle::File>(&read->contents())) {
        check_file(*file);
    }

    if (const auto* directory = get_if<Bundle::Directory>(&read->contents())) {
        check_directory(*directory);
    }

    if (!holds_alternative<Bundle::Signed>(read->contents())
        && !holds_alternative<Bundle::PasswordProtected>(read->contents())) {
        check_rewriting(*read);
    }

    return 0;
}
