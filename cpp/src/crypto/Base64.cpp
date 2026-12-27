#include "Base64.hpp"

#include <cstddef>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "types/Constants.hpp"
#include "types/Converter.hpp"

using std::byte;
using std::invalid_argument;
using std::size_t;
using std::string;
using std::string_view;
using std::to_integer;
using std::vector;
using types::bits_per_byte;
using types::Converter;

namespace {

constexpr string_view characters = "ABCDEFGHIJKLMNOPQRSTUVWXYZ"
                                   "abcdefghijklmnopqrstuvwxyz0123456789+/";
// Each group of 3 bytes is written as 4 characters of 6 bits each.
constexpr size_t bits_per_character = 6;
constexpr size_t bytes_per_group = 3;
constexpr size_t characters_per_group = 4;
constexpr unsigned int byte_mask = 0xFFU;
constexpr unsigned int character_mask = 0x3FU;
constexpr char padding = '=';
// What character_value() gives for padding.
constexpr int padding_value = -1;

int character_value(char character) {
    if (padding == character) {
        return padding_value;
    }

    const auto found_position = characters.find(character);

    if (string_view::npos == found_position) {
        throw invalid_argument("Invalid Base64 character encountered");
    }

    return static_cast<int>(found_position);
}

} // namespace

namespace crypto {

string Base64::encode(const vector<byte>& data) {
    string encoded_result;
    // Only its low bits are read, so it may wrap around: unsigned, where
    // shifting a signed int past its top bit is undefined.
    unsigned int accumulator = 0;
    // How many of the accumulator's low bits are yet to be written.
    size_t pending_bits = 0;

    encoded_result.reserve(((data.size() + bytes_per_group - 1) / bytes_per_group)
                           * characters_per_group);

    for (const auto byte_item : data) {
        accumulator = (accumulator << bits_per_byte)
                      | to_integer<unsigned int>(byte_item);
        pending_bits += bits_per_byte;

        while (pending_bits >= bits_per_character) {
            pending_bits -= bits_per_character;
            encoded_result.push_back(characters.at((accumulator >> pending_bits) & character_mask));
        }
    }

    if (pending_bits > 0) {
        encoded_result.push_back(
            characters.at((accumulator << (bits_per_character - pending_bits)) & character_mask));
    }

    while (encoded_result.size() % characters_per_group != 0) {
        encoded_result.push_back(padding);
    }

    return encoded_result;
}

string Base64::encode(string_view data) {
    return encode(Converter::bytes_of(data));
}

vector<byte> Base64::decode(string_view encoded_string) {
    if (encoded_string.size() % characters_per_group != 0) {
        throw invalid_argument("Invalid Base64 string length");
    }

    vector<byte> decoded_bytes;

    decoded_bytes.reserve((encoded_string.size() / characters_per_group) * bytes_per_group);

    // Process input four characters at a time
    for (size_t index = 0; index < encoded_string.size(); index += characters_per_group) {
        const auto group = encoded_string.substr(index, characters_per_group);
        // The group's 6-bit values, combined into a 24-bit block, with
        // padding as zeros.
        unsigned int triple = 0;

        for (size_t position = 0; position < characters_per_group; ++position) {
            const auto value = character_value(group.at(position));

            // The first two characters of a group are never padding.
            if (padding_value == value && position < 2) {
                throw invalid_argument("Invalid Base64 padding position");
            }

            triple = (triple << bits_per_character)
                     | (padding_value == value ? 0U : static_cast<unsigned int>(value));
        }

        // Extract the decoded bytes based on padding presence
        decoded_bytes.push_back(
            static_cast<byte>((triple >> (2 * bits_per_byte)) & byte_mask));

        if (group.at(2) != padding) {
            decoded_bytes.push_back(
                static_cast<byte>((triple >> bits_per_byte) & byte_mask));
        }

        if (group.at(3) != padding) {
            decoded_bytes.push_back(static_cast<byte>(triple & byte_mask));
        }
    }

    return decoded_bytes;
}

} // namespace crypto
