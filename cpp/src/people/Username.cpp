#include "Username.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "drop/Target.hpp"
#include "types/Converter.hpp"
#include "unicode/CaseFold.hpp"
#include "unicode/Nfc.hpp"

using drop::Target;
using std::array;
using std::find;
using std::invalid_argument;
using std::size_t;
using std::string;
using std::string_view;
using std::to_string;
using std::uint32_t;
using types::Converter;
using unicode::CaseFold;
using unicode::Nfc;

namespace {

constexpr size_t max_characters = 64;

// What Python's str.strip takes off, as every node must normalize alike.
constexpr array<uint32_t, 29> white_space = {
    0x0009,
    0x000A,
    0x000B,
    0x000C,
    0x000D,
    0x001C,
    0x001D,
    0x001E,
    0x001F,
    0x0020,
    0x0085,
    0x00A0,
    0x1680,
    0x2000,
    0x2001,
    0x2002,
    0x2003,
    0x2004,
    0x2005,
    0x2006,
    0x2007,
    0x2008,
    0x2009,
    0x200A,
    0x2028,
    0x2029,
    0x202F,
    0x205F,
    0x3000,
};

bool is_white_space(uint32_t character) {
    return find(white_space.begin(), white_space.end(), character) != white_space.end();
}

// Whether Unicode's general category of character is Cc.
bool is_control(uint32_t character) noexcept {
    constexpr uint32_t first_printable = 0x20;
    constexpr uint32_t delete_character = 0x7F;
    constexpr uint32_t controls_end = 0xA0;

    return character < first_printable
           || (delete_character <= character && character < controls_end);
}

string_view without_white_space_around(string_view text) {
    size_t first = 0;
    size_t end = 0;

    for (size_t cursor = 0; cursor < text.size();) {
        const auto start = cursor;

        if (!is_white_space(Converter::next_code_point(text, cursor))) {
            first = 0 == end ? start : first;
            end = cursor;
        }
    }

    return text.substr(first, end - first);
}

// Throws std::invalid_argument for normalized text no username may be.
void check(string_view text) {
    size_t characters = 0;

    for (size_t cursor = 0; cursor < text.size(); ++characters) {
        if (is_control(Converter::next_code_point(text, cursor))) {
            throw invalid_argument("A username must hold no control character");
        }
    }

    if (0 == characters || max_characters < characters) {
        throw invalid_argument("A username must be from 1 to " + to_string(max_characters)
                               + " characters, not " + to_string(characters));
    }
}

} // namespace

namespace people {

Username Username::parse(string_view text) {
    if (!Converter::is_utf8(text)) {
        throw invalid_argument("A username must be UTF-8");
    }

    // Composed before it is folded too, as the Python node does: folding first
    // can leave its marks in another order.
    auto normalized =
        Nfc::normalize(CaseFold::fold(Nfc::normalize(without_white_space_around(text))));

    check(normalized);
    return Username(std::move(normalized));
}

const string& Username::to_string() const noexcept {
    return m_text;
}

Target Username::drop_target() const {
    return Target::of("user:" + m_text);
}

Username::Username(string text)
    : m_text(std::move(text)) {}

} // namespace people
