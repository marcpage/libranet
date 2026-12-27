#pragma once

#include <cstddef>
#include <string_view>

namespace types {

constexpr auto Kilobyte = 1'024UL;
constexpr auto Megabyte = 1'024UL * Kilobyte;
constexpr auto Gigabyte = 1'024UL * Megabyte;

constexpr std::size_t bits_per_byte = 8;

constexpr std::string_view decimal_digits = "0123456789";

// A node writes hex in lower case, and reads it in either.
constexpr std::string_view hex_digits = "0123456789abcdef";
constexpr std::string_view hex_digits_either_case = "0123456789abcdefABCDEF";
constexpr std::size_t bits_per_hex_digit = 4;
constexpr auto hex_digit_mask = 0x0FU;

// Safeguards, as the protocol sets no limit (HttpApi §21): a list as large as
// the Python node's storage.max_decompressed_list_bytes allows, and content as
// large as it reads a bundle.
constexpr std::size_t max_decompressed_list_size = 4 * Megabyte;
constexpr std::size_t max_decompressed_content_size = 16 * Megabyte;

// Read at a time where what is asked for may be more than the input holds.
constexpr std::size_t piece_size = 64 * Kilobyte;

} // namespace types
