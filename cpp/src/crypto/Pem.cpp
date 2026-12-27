#include "Pem.hpp"

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "Base64.hpp"
#include "types/Converter.hpp"

using std::back_inserter;
using std::byte;
using std::copy_if;
using std::invalid_argument;
using std::size_t;
using std::string;
using std::string_view;
using std::vector;
using types::Converter;

namespace crypto {

string Pem::wrap(string_view label, const vector<byte>& der_bytes) {
    constexpr auto approximate_overhead = 40;
    constexpr auto base64_characters_per_line = 64;
    const auto base64_encoded = Base64::encode(der_bytes);
    string wrapped_pem;

    wrapped_pem.reserve((label.size() * 2) + base64_encoded.size() + approximate_overhead);
    wrapped_pem.append("-----BEGIN ");
    wrapped_pem.append(label);
    wrapped_pem.append("-----\n");

    size_t character_count = 0;

    for (const char character : base64_encoded) {
        wrapped_pem.push_back(character);
        character_count++;

        if (base64_characters_per_line == character_count) {
            wrapped_pem.push_back('\n');
            character_count = 0;
        }
    }

    if (character_count > 0) {
        wrapped_pem.push_back('\n');
    }

    wrapped_pem.append("-----END ");
    wrapped_pem.append(label);
    wrapped_pem.append("-----\n");

    return wrapped_pem;
}

string Pem::wrap(string_view label, string_view der_string) {
    return wrap(label, Converter::bytes_of(der_string));
}

Pem::Unwrapped Pem::unwrap(string_view pem_string) {
    constexpr string_view begin_prefix = "-----BEGIN ";
    constexpr string_view end_prefix = "-----END ";
    constexpr string_view suffix = "-----";
    const auto begin_position = pem_string.find(begin_prefix);

    if (string_view::npos == begin_position) {
        throw invalid_argument("PEM string is missing BEGIN header");
    }

    const auto label_start = begin_position + begin_prefix.size();
    const auto label_end = pem_string.find(suffix, label_start);

    if (string_view::npos == label_end) {
        throw invalid_argument("Malformed PEM BEGIN header");
    }

    string label(pem_string.substr(label_start, label_end - label_start));
    const auto expected_end = string(end_prefix) + label + string(suffix);
    const auto end_position = pem_string.find(expected_end, label_end);

    if (string_view::npos == end_position) {
        throw invalid_argument("PEM string missing matching END footer for label: "
                               + label);
    }

    const auto content_start = label_end + suffix.size();
    const auto base64_content = pem_string.substr(content_start, end_position - content_start);

    string cleaned_base64;

    cleaned_base64.reserve(base64_content.size());

    copy_if(base64_content.begin(), base64_content.end(), back_inserter(cleaned_base64),
            [](char character) {
        return character != ' ' && character != '\t' && character != '\r' && character != '\n';
    });

    return Unwrapped{std::move(label), Base64::decode(cleaned_base64)};
}

} // namespace crypto
