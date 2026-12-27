#include "StructuredField.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <numeric>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#include "Tokens.hpp"
#include "crypto/Base64.hpp"
#include "types/Constants.hpp"

using crypto::Base64;
using http::StructuredField;
using http::Tokens;
using std::accumulate;
using std::all_of;
using std::any_of;
using std::decay_t;
using std::find_if;
using std::for_each;
using std::get_if;
using std::int64_t;
using std::invalid_argument;
using std::is_same_v;
using std::nullopt;
using std::optional;
using std::pair;
using std::size_t;
using std::string;
using std::string_view;
using std::vector;
using std::visit;
using types::decimal_digits;
using types::Kilobyte;

namespace {

using Bytes = StructuredField::Bytes;
using InnerList = StructuredField::InnerList;
using Item = StructuredField::Item;
using Member = StructuredField::Member;
using Parameters = StructuredField::Parameters;
using Token = StructuredField::Token;
using Value = StructuredField::Value;

// How a key or a token is spelled: the characters it may start with, and
// those that may follow, which are rest and more together.
struct Spelling {
    string_view first;
    string_view rest;
    string_view more;
};

// RFC 9651 §3.1.2: lcalpha or "*", then lcalpha, DIGIT, "_", "-", ".",
// or "*".
constexpr Spelling key_spelling{
    "abcdefghijklmnopqrstuvwxyz*",
    "abcdefghijklmnopqrstuvwxyz0123456789",
    "_-.*",
};

// RFC 9651 §3.3.4: ALPHA or "*", then tchar (RFC 9110 §5.6.2), ":", or
// "/".
constexpr Spelling token_spelling{
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz*",
    Tokens::characters,
    ":/",
};

// RFC 9651 §3.3.5: base64's alphabet, with its padding.
constexpr string_view base64_characters = "ABCDEFGHIJKLMNOPQRSTUVWXYZ"
                                          "abcdefghijklmnopqrstuvwxyz0123456789+/=";
// Base64 is written in groups of 4 characters, which RFC 9651 §4.2.7 lets
// a byte sequence leave unpadded.
constexpr size_t base64_group_size = 4;

// RFC 9651 §3.3.1: an integer has at most 15 digits.
constexpr size_t max_integer_digits = 15;
constexpr int64_t max_integer = 999'999'999'999'999;
constexpr int64_t decimal_base = 10;
// The fewest RFC 9651 lets a parser take (§3.2, §3.1.1, §3.1.2).
constexpr size_t max_members = 1 * Kilobyte;
constexpr size_t max_inner_list_items = 256;
constexpr size_t max_parameters = 256;

bool is_one_of(string_view characters, char character) noexcept {
    return string_view::npos != characters.find(character);
}

bool is_spelled(string_view text, const Spelling& spelling) {
    const auto may_follow = [&spelling](char character) {
        return is_one_of(spelling.rest, character) || is_one_of(spelling.more, character);
    };

    return !text.empty()
           && is_one_of(spelling.first, text.front())
           && all_of(text.begin(), text.end(), may_follow);
}

// RFC 9651 §3.3.3: a string holds only %x20-7E.
bool is_printable(char character) noexcept {
    return ' ' <= character && character <= '~';
}

// Whether value is the boolean true, which a member or a parameter writes as
// its key alone (RFC 9651 §4.1.2, §4.1.1.2).
bool is_true(const Value& value) noexcept {
    const auto* const flag = get_if<bool>(&value);

    return nullptr != flag && *flag;
}

// The bytes base64 gives, padded if it is not. Throws std::invalid_argument
// for padding with more after it, which crypto::Base64 would take as data.
Bytes decoded(string_view base64) {
    const auto padding = base64.find('=');

    if (string_view::npos != padding
        && string_view::npos != base64.find_first_not_of('=', padding)) {
        throw invalid_argument("A structured field byte sequence is padded only at its end");
    }

    string padded(base64);

    while (padded.size() % base64_group_size != 0) {
        padded += '=';
    }

    return Base64::decode(padded);
}

// Sets key's value in entries, in the place key has, or after the others, as
// RFC 9651 §4.2.2 and §4.2.3.2 read a key given twice. Throws
// std::invalid_argument for one entry more than max_entries.
template<typename Type>
void put(vector<pair<string, Type>>& entries, string key, Type value, size_t max_entries) {
    for (auto& [name, existing] : entries) {
        if (name == key) {
            existing = std::move(value);
            return;
        }
    }

    if (entries.size() >= max_entries) {
        throw invalid_argument("A structured field holds at most "
                               + std::to_string(max_entries)
                               + " members, items, or parameters in one place");
    }

    entries.emplace_back(std::move(key), std::move(value));
}

void check_key(string_view key) {
    if (!is_spelled(key, key_spelling)) {
        throw invalid_argument("Not a structured field key: " + string(key));
    }
}

void check_value(const Value& value) {
    const auto check = [](const auto& kind) {
        using Kind = decay_t<decltype(kind)>;

        if constexpr (is_same_v<Kind, int64_t>) {
            if (kind < -max_integer || kind > max_integer) {
                throw invalid_argument("A structured field integer has at most 15 digits: "
                                       + std::to_string(kind));
            }
        } else if constexpr (is_same_v<Kind, string>) {
            if (!all_of(kind.begin(), kind.end(), is_printable)) {
                throw invalid_argument(
                    "A structured field string holds only printable ASCII");
            }
        } else if constexpr (is_same_v<Kind, Token>) {
            if (!is_spelled(kind.text, token_spelling)) {
                throw invalid_argument("Not a structured field token: " + kind.text);
            }
        } else {
            // Any bytes, and either boolean, can be written.
            static_assert(is_same_v<Kind, Bytes> || is_same_v<Kind, bool>);
        }
    };

    visit(check, value);
}

void check_parameters(const Parameters& parameters) {
    if (parameters.size() > max_parameters) {
        throw invalid_argument("A structured field item or inner list has at most "
                               + std::to_string(max_parameters)
                               + " parameters");
    }

    for (auto parameter = parameters.begin(); parameter != parameters.end(); ++parameter) {
        check_key(parameter->first);
        check_value(parameter->second);

        const auto is_same_key = [&parameter](const auto& earlier) {
            return earlier.first == parameter->first;
        };

        if (any_of(parameters.begin(), parameter, is_same_key)) {
            throw invalid_argument("A structured field parameter is given twice: "
                                   + parameter->first);
        }
    }
}

void check_item(const Item& item) {
    check_value(item.value);
    check_parameters(item.parameters);
}

void check_member(const Member& value) {
    const auto check = [](const auto& kind) {
        using Kind = decay_t<decltype(kind)>;

        if constexpr (is_same_v<Kind, Item>) {
            check_item(kind);
        } else {
            static_assert(is_same_v<Kind, InnerList>);

            if (kind.items.size() > max_inner_list_items) {
                throw invalid_argument("A structured field inner list has at most "
                                       + std::to_string(max_inner_list_items)
                                       + " items");
            }

            for_each(kind.items.begin(), kind.items.end(), check_item);
            check_parameters(kind.parameters);
        }
    };

    visit(check, value);
}

// RFC 9651 §4.1.6: in quotes, with a backslash before each quote and
// backslash.
void write_string(string_view value, string& text) {
    text += '"';

    for (const char character : value) {
        if ('"' == character || '\\' == character) {
            text += '\\';
        }

        text += character;
    }

    text += '"';
}

void write_value(const Value& value, string& text) {
    const auto write = [&text](const auto& kind) {
        using Kind = decay_t<decltype(kind)>;

        if constexpr (is_same_v<Kind, int64_t>) {
            text += std::to_string(kind);
        } else if constexpr (is_same_v<Kind, string>) {
            write_string(kind, text);
        } else if constexpr (is_same_v<Kind, Token>) {
            text += kind.text;
        } else if constexpr (is_same_v<Kind, Bytes>) {
            text += ':' + Base64::encode(kind) + ':';
        } else {
            static_assert(is_same_v<Kind, bool>);
            text += kind ? "?1" : "?0";
        }
    };

    visit(write, value);
}

void write_parameters(const Parameters& parameters, string& text) {
    for (const auto& [key, value] : parameters) {
        text += ';';
        text += key;

        if (!is_true(value)) {
            text += '=';
            write_value(value, text);
        }
    }
}

void write_item(const Item& item, string& text) {
    write_value(item.value, text);
    write_parameters(item.parameters, text);
}

void write_inner_list(const InnerList& list, string& text) {
    text += '(';

    for (size_t index = 0; index < list.items.size(); ++index) {
        if (index > 0) {
            text += ' ';
        }

        write_item(list.items.at(index), text);
    }

    text += ')';
    write_parameters(list.parameters, text);
}

void write_member(const Member& value, string& text) {
    const auto write = [&text](const auto& kind) {
        using Kind = decay_t<decltype(kind)>;

        if constexpr (is_same_v<Kind, Item>) {
            if (is_true(kind.value)) {
                write_parameters(kind.parameters, text);
            } else {
                text += '=';
                write_item(kind, text);
            }
        } else {
            static_assert(is_same_v<Kind, InnerList>);
            text += '=';
            write_inner_list(kind, text);
        }
    };

    visit(write, value);
}

// Reads the dictionary RFC 9651 §4.2.2 gives, from the start of a field's
// value.
class Parser {
public:
    explicit Parser(string_view input) noexcept;
    [[nodiscard]] StructuredField parse();

private:
    string_view m_input;
    size_t m_cursor = 0;

    [[nodiscard]] bool _at_end() const noexcept;
    [[nodiscard]] char _peek() const;
    char _get();
    bool _consume(char expected);
    void _expect(char expected);
    void _skip_spaces();
    void _skip_whitespace();
    string_view _take_while(string_view characters, string_view more = {});

    string _parse_key();
    Member _parse_member();
    InnerList _parse_inner_list();
    Item _parse_item();
    Parameters _parse_parameters();
    Value _parse_bare_item();
    int64_t _parse_integer();
    string _parse_string();
    Token _parse_token();
    Bytes _parse_bytes();
    bool _parse_boolean();
};

Parser::Parser(string_view input) noexcept
    : m_input(input) {}

StructuredField Parser::parse() {
    StructuredField dictionary;

    _skip_spaces();

    while (!_at_end()) {
        auto key = _parse_key();
        auto value = _parse_member();

        dictionary.set(std::move(key), std::move(value));
        _skip_whitespace();

        if (_at_end()) {
            break;
        }

        _expect(',');
        _skip_whitespace();

        if (_at_end()) {
            throw invalid_argument("A structured field cannot end with a comma");
        }
    }

    return dictionary;
}

bool Parser::_at_end() const noexcept {
    return m_cursor >= m_input.size();
}

// The next character, or '\0' at the end, which nothing reads as a
// character it takes.
char Parser::_peek() const {
    return _at_end() ? '\0' : m_input.at(m_cursor);
}

char Parser::_get() {
    if (_at_end()) {
        throw invalid_argument("A structured field ends too soon");
    }

    return m_input.at(m_cursor++);
}

bool Parser::_consume(char expected) {
    if (!_at_end() && expected == m_input.at(m_cursor)) {
        ++m_cursor;
        return true;
    }

    return false;
}

void Parser::_expect(char expected) {
    if (!_consume(expected)) {
        throw invalid_argument(string("Expected '") + expected
                               + "' in a structured field at "
                               + std::to_string(m_cursor));
    }
}

void Parser::_skip_spaces() {
    while (' ' == _peek()) {
        ++m_cursor;
    }
}

// RFC 9651 §4.2.2 takes OWS, spaces and tabs, around a dictionary's commas.
void Parser::_skip_whitespace() {
    while (' ' == _peek() || '\t' == _peek()) {
        ++m_cursor;
    }
}

// The characters read next, up to the first that is among neither characters
// nor more.
string_view Parser::_take_while(string_view characters,
                                string_view more) {
    const auto start = m_cursor;

    while (is_one_of(characters, _peek()) || is_one_of(more, _peek())) {
        ++m_cursor;
    }

    return m_input.substr(start, m_cursor - start);
}

string Parser::_parse_key() {
    if (!is_one_of(key_spelling.first, _peek())) {
        throw invalid_argument("Expected a key in a structured field at "
                               + std::to_string(m_cursor));
    }

    return string(_take_while(key_spelling.rest, key_spelling.more));
}

// What follows a key: "=" and an item or inner list, or, for an item that is
// true, its parameters alone (RFC 9651 §4.2.2).
Member Parser::_parse_member() {
    if (!_consume('=')) {
        auto parameters = _parse_parameters();

        return Item{true, std::move(parameters)};
    }

    if ('(' == _peek()) {
        return _parse_inner_list();
    }

    return _parse_item();
}

// RFC 9651 §4.2.1.2: items, one or more spaces between each.
InnerList Parser::_parse_inner_list() {
    InnerList list;

    _expect('(');
    _skip_spaces();

    while (!_consume(')')) {
        list.items.push_back(_parse_item());

        if (' ' != _peek() && ')' != _peek()) {
            throw invalid_argument("Expected ' ' or ')' in a structured field at "
                                   + std::to_string(m_cursor));
        }

        _skip_spaces();
    }

    list.parameters = _parse_parameters();
    return list;
}

Item Parser::_parse_item() {
    auto value = _parse_bare_item();
    auto parameters = _parse_parameters();

    return Item{std::move(value), std::move(parameters)};
}

// RFC 9651 §4.2.3.2: each ";", then a key, and "=" and its value if it is not
// true.
Parameters Parser::_parse_parameters() {
    Parameters parameters;

    while (_consume(';')) {
        _skip_spaces();

        auto key = _parse_key();
        auto value = _consume('=') ? _parse_bare_item() : Value(true);

        put(parameters, std::move(key), std::move(value), max_parameters);
    }

    return parameters;
}

// RFC 9651 §4.2.3.1, but for a decimal, whose '.' is left unread, and so
// refused by what reads after it, and a date or a display string, refused as
// no item at all.
Value Parser::_parse_bare_item() {
    const auto character = _peek();

    if ('-' == character || is_one_of(decimal_digits, character)) {
        return _parse_integer();
    }

    if ('"' == character) {
        return _parse_string();
    }

    if (':' == character) {
        return _parse_bytes();
    }

    if ('?' == character) {
        return _parse_boolean();
    }

    if (is_one_of(token_spelling.first, character)) {
        return _parse_token();
    }

    throw invalid_argument("Expected an item in a structured field at "
                           + std::to_string(m_cursor));
}

// RFC 9651 §4.2.4, for an integer.
int64_t Parser::_parse_integer() {
    const bool is_negative = _consume('-');
    const auto number = _take_while(decimal_digits);

    if (number.empty() || number.size() > max_integer_digits) {
        throw invalid_argument("A structured field integer has 1 to 15 digits: "
                               + string(number));
    }

    const auto add_digit = [](int64_t sum, char digit) {
        return (sum * decimal_base) + (digit - '0');
    };
    const auto magnitude = accumulate(number.begin(), number.end(), int64_t{0},
                                      add_digit);

    return is_negative ? -magnitude : magnitude;
}

// RFC 9651 §4.2.5.
string Parser::_parse_string() {
    string text;

    _expect('"');

    while (true) {
        const char character = _get();

        if ('"' == character) {
            return text;
        }

        if (!is_printable(character)) {
            throw invalid_argument("A structured field string holds only printable ASCII");
        }

        if ('\\' == character) {
            const char escaped = _get();

            if ('"' != escaped && '\\' != escaped) {
                throw invalid_argument("A structured field string escapes only '\"' and '\\'");
            }

            text += escaped;
        } else {
            text += character;
        }
    }
}

// RFC 9651 §4.2.6. What reads a bare item has seen that it starts as a token
// does.
Token Parser::_parse_token() {
    return Token{string(_take_while(token_spelling.rest, token_spelling.more))};
}

// RFC 9651 §4.2.7: base64 between colons.
Bytes Parser::_parse_bytes() {
    _expect(':');

    const auto end = m_input.find(':', m_cursor);

    if (string_view::npos == end) {
        throw invalid_argument("A structured field byte sequence needs a closing ':'");
    }

    const auto base64 = m_input.substr(m_cursor, end - m_cursor);
    const auto is_base64 = [](char character) { return is_one_of(base64_characters, character); };

    m_cursor = end + 1;

    if (!all_of(base64.begin(), base64.end(), is_base64)) {
        throw invalid_argument("A structured field byte sequence holds only base64");
    }

    return decoded(base64);
}

// RFC 9651 §4.2.8.
bool Parser::_parse_boolean() {
    _expect('?');

    if (_consume('1')) {
        return true;
    }

    if (_consume('0')) {
        return false;
    }

    throw invalid_argument("A structured field boolean is ?1 or ?0");
}

} // namespace

namespace http {

bool StructuredField::InnerList::has(string_view text) const {
    return any_of(items.begin(), items.end(), [text](const Item& item) {
        const auto* const held = get_if<string>(&item.value);

        return nullptr != held && text == *held;
    });
}

optional<StructuredField::Value>
StructuredField::InnerList::parameter(string_view key) const {
    const auto found = find_if(parameters.begin(), parameters.end(),
                               [key](const auto& parameter) {
        return key == parameter.first;
    });

    if (found == parameters.end()) {
        return nullopt;
    }

    return found->second;
}

bool operator==(const StructuredField::Token& left, const StructuredField::Token& right) {
    return left.text == right.text;
}

bool operator==(const StructuredField::Item& left, const StructuredField::Item& right) {
    return left.value == right.value && left.parameters == right.parameters;
}

bool operator==(const StructuredField::InnerList& left,
                const StructuredField::InnerList& right) {
    return left.items == right.items && left.parameters == right.parameters;
}

bool operator!=(const StructuredField::Token& left, const StructuredField::Token& right) {
    return !(left == right);
}

bool operator!=(const StructuredField::Item& left, const StructuredField::Item& right) {
    return !(left == right);
}

bool operator!=(const StructuredField::InnerList& left,
                const StructuredField::InnerList& right) {
    return !(left == right);
}

StructuredField StructuredField::parse(string_view text) {
    Parser parser(text);

    return parser.parse();
}

const StructuredField::Members& StructuredField::members() const noexcept {
    return m_members;
}

optional<StructuredField::Member> StructuredField::member(string_view key) const {
    for (const auto& [name, value] : m_members) {
        if (name == key) {
            return value;
        }
    }

    return nullopt;
}

void StructuredField::set(string key, Member value) {
    check_key(key);
    check_member(value);
    put(m_members, std::move(key), std::move(value), max_members);
}

string StructuredField::to_string() const {
    string text;

    for (const auto& [key, value] : m_members) {
        if (!text.empty()) {
            text += ", ";
        }

        text += key;
        write_member(value, text);
    }

    return text;
}

bool operator==(const StructuredField& left, const StructuredField& right) {
    return left.m_members == right.m_members;
}

bool operator!=(const StructuredField& left, const StructuredField& right) {
    return !(left == right);
}

} // namespace http
