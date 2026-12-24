// libFuzzer calls this with inputs it makes up. Bundle::parse() turns down
// what is not a bundle with std::invalid_argument; anything else it does with
// an input, such as crash, hang, or throw something else, is a fault. A
// file's sizes, where it takes them, must be as many as its parts, and add up
// to the size its metadata gives, and its content type must be fit to send in
// a header.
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

namespace {

void check(bool holds, const std::string& fault) {
    if (!holds) {
        std::cerr << fault << '\n';
        std::abort();
    }
}

bool is_printable(const std::string& text) {
    return std::all_of(text.begin(), text.end(),
                       [](char character) { return character >= ' ' && character <= '~'; });
}

void check_file(const Bundle::File& file) {
    const auto& metadata = file.metadata();

    if (file.sizes()) {
        const auto& sizes = *file.sizes();
        const auto total = std::accumulate(sizes.begin(), sizes.end(), std::uint64_t{0});

        check(sizes.size() == file.parts().size(), "Bundle took sizes not as many as the parts");
        check(!metadata.size || total == *metadata.size,
              "Bundle took sizes that do not add up to the file's");
    }

    check(!metadata.content_type || is_printable(*metadata.content_type),
          "Bundle took a content type that cannot be sent in a header");
}

void check_directory(const Bundle::Directory& directory) {
    for (const auto& [path, entry] : directory.entries) {
        const auto* file = entry ? std::get_if<Bundle::File>(&*entry) : nullptr;

        if (nullptr != file) {
            check_file(*file);
        }
    }
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    std::string input(size, '\0');
    std::copy_n(data, size, input.begin());
    std::optional<Bundle> read;

    try {
        read = Bundle::parse(input);
    } catch (const std::invalid_argument&) {
        return 0;
    }

    if (const auto* file = std::get_if<Bundle::File>(&read->contents())) {
        check_file(*file);
    }

    if (const auto* directory = std::get_if<Bundle::Directory>(&read->contents())) {
        check_directory(*directory);
    }

    return 0;
}
