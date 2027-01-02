#pragma once

#include <cstddef>
#include <cstdint>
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
constexpr std::size_t hex_digits_per_byte = bits_per_byte / bits_per_hex_digit;
constexpr auto hex_digit_mask = 0x0FU;

constexpr std::string_view ascii_whitespace = " \t\n\v\f\r";

// The surrogates UTF-16 takes, which are no characters: high ones, then low
// ones, up to surrogates_end, which is not one (RFC 3629 §3).
constexpr std::uint32_t high_surrogate_first = 0xD800;
constexpr std::uint32_t low_surrogate_first = 0xDC00;
constexpr std::uint32_t surrogates_end = 0xE000;

// The largest block, as it is sent, and so the largest list (HttpApi §7.1,
// §10.6, §10.7.1).
constexpr std::size_t max_block_size = 1 * Megabyte;

// As the Python node allows: far more than the PEM of any key it takes.
constexpr std::size_t max_public_key_size = 64 * Kilobyte;

// The fewest bits a person's RSA key may have (HttpApi §11.3).
constexpr int min_person_key_bits = 2'048;

// Safeguards, as the protocol sets no limit (HttpApi §21): a list as large as
// the Python node's storage.max_decompressed_list_bytes allows, and content as
// large as it reads a bundle.
constexpr std::size_t max_decompressed_list_size = 4 * Megabyte;
constexpr std::size_t max_decompressed_content_size = 16 * Megabyte;

// Read, or decompressed, at a time where what is asked for may be more than
// the input holds.
constexpr std::size_t read_chunk_size = 64 * Kilobyte;

// The year std::tm counts years from.
constexpr int tm_first_year = 1900;
// In seconds since 1970: past the last year an RFC 3339 timestamp can say.
constexpr std::int64_t start_of_year_10000 = 253'402'300'800;

} // namespace types
