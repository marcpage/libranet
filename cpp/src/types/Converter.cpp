#include "Converter.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <numeric>
#include <stdexcept>
#include <string>
#include <string_view>

#include "Constants.hpp"

using std::accumulate;
using std::array;
using std::equal;
using std::find_if;
using std::invalid_argument;
using std::min;
using std::size_t;
using std::string;
using std::string_view;
using std::to_integer;
using std::to_string;
using std::tolower;
using std::transform;
using std::uint32_t;
using std::uint64_t;

namespace {

constexpr size_t digits_per_byte = 2;

// The bytes a character in UTF-8 may start with, first_low to first_high;
// those its second byte may be, second_low to second_high; and how many
// bytes it takes. The second bytes leave out a character written longer
// than it need be, one past U+10FFFF, and the surrogates UTF-16 takes:
// RFC 3629 §4.
struct Utf8Start {
    unsigned char first_low;
    unsigned char first_high;
    unsigned char second_low;
    unsigned char second_high;
    size_t length;
};

constexpr array utf8_starts{
    Utf8Start{0x00U, 0x7FU, 0x00U, 0x00U, 1},
    Utf8Start{0xC2U, 0xDFU, 0x80U, 0xBFU, 2},
    Utf8Start{0xE0U, 0xE0U, 0xA0U, 0xBFU, 3},
    Utf8Start{0xE1U, 0xECU, 0x80U, 0xBFU, 3},
    Utf8Start{0xEDU, 0xEDU, 0x80U, 0x9FU, 3},
    Utf8Start{0xEEU, 0xEFU, 0x80U, 0xBFU, 3},
    Utf8Start{0xF0U, 0xF0U, 0x90U, 0xBFU, 4},
    Utf8Start{0xF1U, 0xF3U, 0x80U, 0xBFU, 4},
    Utf8Start{0xF4U, 0xF4U, 0x80U, 0x8FU, 4},
};
// What each byte of a character in UTF-8 after its second may be.
constexpr unsigned char utf8_tail_low = 0x80U;
constexpr unsigned char utf8_tail_high = 0xBFU;
// The bits of the character that each of those bytes holds.
constexpr uint32_t utf8_tail_mask = 0x3FU;
constexpr unsigned int utf8_tail_bits = 6;

// Whether UTF-8 has code_point: it has none past U+10FFFF, and none of the
// surrogates UTF-16 takes (RFC 3629 §3).
bool is_character(uint32_t code_point) noexcept {
    constexpr uint32_t last_code_point = 0x10FFFF;
    constexpr uint32_t surrogates_begin = 0xD800;
    constexpr uint32_t surrogates_end = 0xE000;

    return code_point <= last_code_point
           && (code_point < surrogates_begin || surrogates_end <= code_point);
}

// Whether text holds the bytes after the first of the character it starts
// with, which start describes.
bool has_rest_of(string_view text, const Utf8Start& start) {
    if (text.size() < start.length) {
        return false;
    }

    for (size_t index = 1; index < start.length; ++index) {
        const auto byte = static_cast<unsigned char>(text.at(index));
        const auto low = 1 == index ? start.second_low : utf8_tail_low;
        const auto high = 1 == index ? start.second_high : utf8_tail_high;

        if (byte < low || high < byte) {
            return false;
        }
    }

    return true;
}

// How many bytes the character in UTF-8 that text starts with takes, or 0 if
// it starts with none.
size_t utf8_length(string_view text) {
    const auto first = static_cast<unsigned char>(text.at(0));
    const auto* const start = find_if(
        utf8_starts.begin(), utf8_starts.end(), [first](const Utf8Start& candidate) {
        return candidate.first_low <= first && first <= candidate.first_high;
    });

    if (utf8_starts.end() == start) {
        return 0;
    }

    return has_rest_of(text, *start) ? start->length : 0;
}

} // namespace

namespace types {

string Converter::lower_case(string_view text) {
    string lower(text);

    transform(lower.begin(), lower.end(), lower.begin(), [](char character) {
        return static_cast<char>(tolower(static_cast<unsigned char>(character)));
    });
    return lower;
}

bool Converter::equal_ignoring_case(string_view left,
                                    string_view right) noexcept {
    return equal(left.begin(), left.end(), right.begin(), right.end(),
                 [](unsigned char left_char, unsigned char right_char) {
        return tolower(left_char) == tolower(right_char);
    });
}

Converter::Bytes Converter::bytes_of(string_view text) {
    Bytes bytes(text.size());

    transform(text.begin(), text.end(), bytes.begin(),
              [](char character) { return static_cast<std::byte>(character); });
    return bytes;
}

string Converter::text_of(const Converter::Bytes& bytes) {
    string text(bytes.size(), '\0');

    transform(bytes.begin(), bytes.end(), text.begin(),
              [](std::byte byte) { return static_cast<char>(byte); });
    return text;
}

string Converter::hex_of(const Converter::Bytes& bytes) {
    string hex;

    hex.reserve(bytes.size() * 2);

    for (const std::byte byte : bytes) {
        const auto value = to_integer<unsigned int>(byte);

        hex.push_back(hex_digits.at(value >> bits_per_hex_digit));
        hex.push_back(hex_digits.at(value & hex_digit_mask));
    }

    return hex;
}

Converter::Bytes Converter::bytes_of_hex(string_view hex_text) {
    if (hex_text.size() % digits_per_byte != 0) {
        throw invalid_argument("Bytes in hex must have two digits each");
    }

    Bytes bytes;

    bytes.reserve(hex_text.size() / digits_per_byte);

    for (size_t start = 0; start < hex_text.size(); start += digits_per_byte) {
        bytes.push_back(static_cast<std::byte>(parse_hex(hex_text.substr(start, digits_per_byte))));
    }

    return bytes;
}

Converter::Bytes Converter::bytes_of_hex(string_view hex_text, size_t size, const string& what) {
    if (hex_text.size() != size * digits_per_byte
        || hex_text.find_first_not_of(hex_digits_either_case) != string_view::npos) {
        throw invalid_argument(what + " must be " + to_string(size) + " bytes in hex");
    }

    return bytes_of_hex(hex_text);
}

uint64_t Converter::hex_digit_value(char hex_digit) {
    const auto lower = static_cast<char>(tolower(static_cast<unsigned char>(hex_digit)));
    const auto value = hex_digits.find(lower);

    // The character is not shown, as it may be from a key.
    if (string_view::npos == value) {
        throw invalid_argument("Not a hex digit");
    }

    return static_cast<uint64_t>(value);
}

uint64_t Converter::parse_hex(string_view hex_text) {
    constexpr auto max_hex_digits = 16;

    if (hex_text.size() > max_hex_digits) {
        throw invalid_argument(string("Too many digits: "
                                      + string(hex_text)
                                      + " ( > " + to_string(max_hex_digits) + ")"));
    }

    const auto append_digit = [](uint64_t read, char digit) {
        return (read << bits_per_hex_digit) | Converter::hex_digit_value(digit);
    };

    return accumulate(hex_text.begin(), hex_text.end(), uint64_t{0}, append_digit);
}

uint32_t Converter::next_hex4(string_view text, size_t& cursor) {
    constexpr size_t digit_count = 4;
    const auto digits = text.substr(min(cursor, text.size()), digit_count);

    if (digits.size() != digit_count
        || digits.find_first_not_of(hex_digits_either_case) != string_view::npos) {
        throw invalid_argument("No four hex digits at position " + to_string(cursor));
    }

    cursor += digit_count;
    return static_cast<uint32_t>(parse_hex(digits));
}

string_view Converter::trimmed(string_view text) {
    constexpr string_view whitespace = " \t\n\v\f\r";
    const auto first = text.find_first_not_of(whitespace);

    if (string_view::npos == first) {
        return {};
    }

    return text.substr(first, text.find_last_not_of(whitespace) - first + 1);
}

bool Converter::is_utf8(string_view text) {
    while (!text.empty()) {
        const auto length = utf8_length(text);

        if (0 == length) {
            return false;
        }

        text.remove_prefix(length);
    }

    return true;
}

string Converter::utf8_of(uint32_t code_point) {
    constexpr uint32_t one_byte_end = 0x80;
    constexpr uint32_t two_byte_end = 0x800;
    constexpr uint32_t three_byte_end = 0x10000;
    constexpr uint32_t two_byte_lead = 0xC0;
    constexpr uint32_t three_byte_lead = 0xE0;
    constexpr uint32_t four_byte_lead = 0xF0;

    if (!is_character(code_point)) {
        throw invalid_argument("Not a character: code point " + to_string(code_point));
    }

    string text;

    const auto byte = [&text](uint32_t value) { text += static_cast<char>(value); };
    const auto tail = [&byte, code_point](unsigned int shift) {
        byte(utf8_tail_low | ((code_point >> shift) & utf8_tail_mask));
    };

    if (code_point < one_byte_end) {
        byte(code_point);
    } else if (code_point < two_byte_end) {
        byte(two_byte_lead | (code_point >> utf8_tail_bits));
        tail(0);
    } else if (code_point < three_byte_end) {
        byte(three_byte_lead | (code_point >> (2 * utf8_tail_bits)));
        tail(utf8_tail_bits);
        tail(0);
    } else {
        byte(four_byte_lead | (code_point >> (3 * utf8_tail_bits)));
        tail(2 * utf8_tail_bits);
        tail(utf8_tail_bits);
        tail(0);
    }

    return text;
}

uint32_t Converter::next_code_point(string_view text, size_t& cursor) {
    const auto length = cursor < text.size() ? utf8_length(text.substr(cursor)) : 0;

    if (0 == length) {
        throw invalid_argument("No character in UTF-8 at position " + to_string(cursor));
    }

    uint32_t first = static_cast<unsigned char>(text.at(cursor));

    // Each byte more that a character takes leaves its first byte one bit
    // less.
    if (length > 1) {
        first &= utf8_tail_mask >> (length - 1);
    }

    const auto tails = text.substr(cursor + 1, length - 1);
    const auto append_tail = [](uint32_t read, char tail) {
        return (read << utf8_tail_bits) | (static_cast<unsigned char>(tail) & utf8_tail_mask);
    };

    cursor += length;
    return accumulate(tails.begin(), tails.end(), first, append_tail);
}

} // namespace types
