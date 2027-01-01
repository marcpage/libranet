#include "Json.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <iostream>
#include <iterator>
#include <map>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#include "Constants.hpp"
#include "Converter.hpp"
#include "logger/Logger.hpp"

using std::all_of;
using std::decay_t;
using std::distance;
using std::domain_error;
using std::errc;
using std::get_if;
using std::holds_alternative;
using std::initializer_list;
using std::int64_t;
using std::invalid_argument;
using std::ios_base;
using std::is_same_v;
using std::isdigit;
using std::isfinite;
using std::istream;
using std::logic_error;
using std::nullopt;
using std::nullptr_t;
using std::optional;
using std::ostream;
using std::ostringstream;
using std::out_of_range;
using std::size_t;
using std::stod;
using std::stoll;
using std::string_view;
using std::to_chars;
using std::to_chars_result;
using std::to_string;
using std::uint32_t;
using std::visit;
using types::bits_per_hex_digit;
using types::Converter;
using types::hex_digit_mask;
using types::hex_digits;
using types::high_surrogate_first;
using types::Json;
using types::low_surrogate_first;
using types::surrogates_end;

namespace {

// A character beyond U+FFFF is escaped as two UTF-16 surrogates, a high
// one and then a low one, each holding ten bits of what is past
// surrogate_pair_base (RFC 8259, section 7).
constexpr uint32_t surrogate_pair_base = 0x10000;
constexpr unsigned int surrogate_bits = 10;

bool is_digit(const char character) {
    return isdigit(static_cast<unsigned char>(character)) != 0;
}

// Appends code_unit, of UTF-16, to text as a \u escape.
void append_escape(uint32_t code_unit, std::string& text) {
    constexpr size_t escape_digits = 4;

    text += "\\u";

    for (size_t digits_left = escape_digits; digits_left > 0; --digits_left) {
        const size_t shift = (digits_left - 1) * bits_per_hex_digit;
        text += hex_digits.at((code_unit >> shift) & hex_digit_mask);
    }
}

// The fewest digits that read back as the same double, with ".0" when they
// have no '.' or exponent, so that they read back as a real number rather
// than as an integer. Throws domain_error for one that is not finite.
void write_real(double value, ostringstream& out_stream) {
    if (!isfinite(value)) {
        throw domain_error("Json: non-finite double values (NaN or Infinity)"
                           " cannot be serialized to JSON");
    }

    // A double's shortest text is at most 24 characters.
    constexpr size_t text_size = 32;
    std::array<char, text_size> text{};
    // std::to_chars takes the end of its buffer as a pointer.
    // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-pointer-arithmetic)
    auto* const end = text.data() + text.size();
    const to_chars_result result = to_chars(text.data(), end, value);

    if (result.ec != errc()) {
        throw logic_error("Json: a double did not fit its text");
    }

    const string_view written(
        text.data(), static_cast<size_t>(distance(text.data(), result.ptr)));
    out_stream << written;

    if (string_view::npos == written.find_first_of(".e")) {
        out_stream << ".0";
    }
}

void escape_string(const std::string& text, ostringstream& out_stream) {
    out_stream << '"';

    for (const auto character : text) {
        switch (character) {
            case '"': out_stream << "\\\""; break;
            case '\\': out_stream << "\\\\"; break;
            case '\b': out_stream << "\\b"; break;
            case '\f': out_stream << "\\f"; break;
            case '\n': out_stream << "\\n"; break;
            case '\r': out_stream << "\\r"; break;
            case '\t': out_stream << "\\t"; break;
            default:
                // Control characters, those below a space, are escaped.
                constexpr unsigned int first_unescaped = 0x20;
                const unsigned int code = static_cast<unsigned char>(character);

                if (code < first_unescaped) {
                    out_stream << "\\u00"
                               << hex_digits.at((code >> bits_per_hex_digit) & hex_digit_mask)
                               << hex_digits.at(code & hex_digit_mask);
                } else {
                    out_stream << character;
                }

                break;
        }
    }

    out_stream << '"';
}

void serialize(const Json& json, ostringstream& out_stream, int indent, int current_indent);

void serialize_array(const Json::Array& elements, ostringstream& out_stream, int indent,
                     int current_indent) {
    if (elements.empty()) {
        out_stream << "[]";
        return;
    }

    const bool pretty = indent >= 0;
    const auto current = static_cast<std::string::size_type>(current_indent);
    const auto indented = current + static_cast<std::string::size_type>(indent);
    const auto indentation = pretty ? std::string(current, ' ') : std::string();
    const auto next_indentation = pretty ? std::string(indented, ' ') : std::string();
    const auto* const newline = pretty ? "\n" : "";

    out_stream << "[" << newline;

    for (size_t index = 0; index < elements.size(); ++index) {
        out_stream << next_indentation;
        serialize(elements.at(index), out_stream, indent, current_indent + indent);

        if (index + 1 < elements.size()) {
            out_stream << ",";
        }

        out_stream << newline;
    }

    out_stream << indentation << "]";
}

void serialize_object(const Json::Object& members, ostringstream& out_stream, int indent,
                      int current_indent) {
    if (members.empty()) {
        out_stream << "{}";
        return;
    }

    const bool pretty = indent >= 0;
    const std::string indentation =
        pretty ? std::string(static_cast<std::string::size_type>(current_indent), ' ') : "";
    const std::string next_indentation =
        pretty ? std::string(static_cast<std::string::size_type>(current_indent + indent), ' ')
               : "";
    const std::string newline = pretty ? "\n" : "";
    const std::string space = pretty ? " " : "";

    out_stream << "{" << newline;

    size_t index = 0;

    for (const auto& [key, value] : members) {
        out_stream << next_indentation;
        escape_string(key, out_stream);
        out_stream << ":" << space;
        serialize(value, out_stream, indent, current_indent + indent);

        if (++index < members.size()) {
            out_stream << ",";
        }

        out_stream << newline;
    }

    out_stream << indentation << "}";
}

void serialize(const Json& json, ostringstream& out_stream, int indent, int current_indent) {
    switch (json.type()) {
        case Json::Type::Null: out_stream << "null"; break;
        case Json::Type::Boolean: out_stream << (json.boolean() ? "true" : "false"); break;
        case Json::Type::Integer: out_stream << json.integer(); break;
        case Json::Type::Real: write_real(json.real(), out_stream); break;
        case Json::Type::String: escape_string(json.string(), out_stream); break;
        case Json::Type::Array:
            serialize_array(json.array(), out_stream, indent, current_indent);
            break;
        case Json::Type::Object:
            serialize_object(json.object(), out_stream, indent, current_indent);
            break;
    }
}

class Parser {
public:
    explicit Parser(string_view input) noexcept;
    Json parse();

private:
    // Arrays and objects may hold each other this deep, and no deeper:
    // each level parsed takes stack, and the input may come from anyone.
    static constexpr size_t max_depth = 128;

    string_view m_input;
    size_t m_cursor = 0;
    size_t m_depth = 0;

    void _skip_whitespace() noexcept;
    [[nodiscard]] char _peek() const noexcept;
    char _get();
    bool _consume(char expected) noexcept;
    bool _skip_digits() noexcept;
    uint32_t _parse_code_point();

    Json _parse_value();
    Json _parse_null();
    Json _parse_boolean();
    Json _parse_number();
    Json _parse_string_value();
    std::string _parse_raw_string();
    Json _parse_array();
    Json _parse_object();
};

Parser::Parser(string_view input) noexcept
    : m_input(input) {}

void Parser::_skip_whitespace() noexcept {
    while (m_cursor < m_input.size()) {
        // Within bounds, as the loop checks; at() could only end the
        // program, from a function that cannot throw.
        // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access)
        const auto character = m_input[m_cursor];

        if (character != ' '
            && character != '\t'
            && character != '\n'
            && character != '\r') {
            break;
        }

        ++m_cursor;
    }
}

char Parser::_peek() const noexcept {
    // Within bounds, as checked; at() could only end the program, from a
    // function that cannot throw.
    // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access)
    return m_cursor < m_input.size() ? m_input[m_cursor] : '\0';
}

char Parser::_get() {
    if (m_cursor >= m_input.size()) {
        throw invalid_argument("Json::parse: unexpected end of input");
    }

    return m_input.at(m_cursor++);
}

bool Parser::_consume(char expected) noexcept {
    if (_peek() == expected) {
        ++m_cursor;
        return true;
    }

    return false;
}

Json Parser::parse() {
    _skip_whitespace();

    Json result = _parse_value();

    _skip_whitespace();

    if (m_cursor < m_input.size()) {
        throw invalid_argument("Json::parse: trailing character at position "
                               + to_string(m_cursor));
    }

    return result;
}

Json Parser::_parse_value() {
    _skip_whitespace();

    const auto character = _peek();

    switch (character) {
        case 'n': return _parse_null();
        case 't':
        case 'f': return _parse_boolean();
        case '"': return _parse_string_value();
        case '[':
        case '{': {
            if (m_depth >= max_depth) {
                throw invalid_argument("Json::parse: arrays and objects nested too deeply");
            }

            ++m_depth;
            Json value = '[' == character ? _parse_array() : _parse_object();
            --m_depth;
            return value;
        }
        case '-': return _parse_number();
        default:
            if (is_digit(character)) {
                return _parse_number();
            }

            throw invalid_argument(std::string("Json::parse: unexpected character '")
                                   + character
                                   + "'");
    }
}

Json Parser::_parse_null() {
    constexpr string_view null_text = "null";

    if (null_text == m_input.substr(m_cursor, null_text.size())) {
        m_cursor += null_text.size();
        return Json(nullptr);
    }

    throw invalid_argument("Json::parse: expected 'null'");
}

Json Parser::_parse_boolean() {
    constexpr string_view true_text = "true";

    if (true_text == m_input.substr(m_cursor, true_text.size())) {
        m_cursor += true_text.size();
        return Json(true);
    }

    constexpr string_view false_text = "false";

    if (false_text == m_input.substr(m_cursor, false_text.size())) {
        m_cursor += false_text.size();
        return Json(false);
    }

    throw invalid_argument("Json::parse: expected boolean");
}

bool Parser::_skip_digits() noexcept {
    const size_t first = m_cursor;

    while (is_digit(_peek())) {
        ++m_cursor;
    }

    return m_cursor > first;
}

Json Parser::_parse_number() {
    const size_t start = m_cursor;

    // A number has digits before any '.', after it, and after any exponent
    // (RFC 8259, section 6).
    if ('-' == _peek()) {
        ++m_cursor;
    }

    if (!_skip_digits()) {
        throw invalid_argument("Json::parse: a number needs digits");
    }

    bool is_real_number = false;

    if ('.' == _peek()) {
        is_real_number = true;

        ++m_cursor;

        if (!_skip_digits()) {
            throw invalid_argument("Json::parse: a number needs digits after its '.'");
        }
    }

    if ('e' == _peek() || 'E' == _peek()) {
        is_real_number = true;
        ++m_cursor;

        if ('+' == _peek() || '-' == _peek()) {
            ++m_cursor;
        }

        if (!_skip_digits()) {
            throw invalid_argument("Json::parse: a number needs digits after its exponent");
        }
    }

    const std::string number_text(m_input.substr(start, m_cursor - start));

    try {
        if (is_real_number) {
            return Json(stod(number_text));
        }

        return Json(static_cast<int64_t>(stoll(number_text)));
    } catch (const out_of_range& error) {
        lDebug << "Could not read a JSON number:" << error.what();
        throw invalid_argument("Json::parse: number out of range");
    }
}

std::string Parser::_parse_raw_string() {
    _get(); // consume opening '"'

    std::string result;

    while (m_cursor < m_input.size()) {
        const char character = _get();

        if ('"' == character) {
            return result;
        }

        if ('\\' == character) {
            const char escape = _get();

            switch (escape) {
                case '"': result += '"'; break;
                case '\\': result += '\\'; break;
                case '/': result += '/'; break;
                case 'b': result += '\b'; break;
                case 'f': result += '\f'; break;
                case 'n': result += '\n'; break;
                case 'r': result += '\r'; break;
                case 't': result += '\t'; break;
                case 'u': result += Converter::utf8_of(_parse_code_point()); break;
                default:
                    result += escape;
                    break;
            }
        } else {
            result += character;
        }
    }

    throw invalid_argument("Json::parse: unterminated string");
}

// The character a \u escape names: four hex digits, or, for one beyond
// U+FFFF, the two escapes of a UTF-16 surrogate pair (RFC 8259, section 7).
uint32_t Parser::_parse_code_point() {
    const uint32_t first = Converter::next_hex4(m_input, m_cursor);

    if (first < high_surrogate_first || first >= surrogates_end) {
        return first;
    }

    if (first >= low_surrogate_first || _get() != '\\' || _get() != 'u') {
        throw invalid_argument("Json::parse: a \\u escape names half a surrogate pair");
    }

    const uint32_t second = Converter::next_hex4(m_input, m_cursor);

    if (second < low_surrogate_first || second >= surrogates_end) {
        throw invalid_argument("Json::parse: a \\u escape names half a surrogate pair");
    }

    return surrogate_pair_base + ((first - high_surrogate_first) << surrogate_bits)
           + (second - low_surrogate_first);
}

Json Parser::_parse_string_value() {
    // Mistaken: the Json keeps the string itself, not a view of it. cppcheck
    // loses Json's constructors in a file that names it with `using`.
    // cppcheck-suppress returnDanglingLifetime
    return Json(_parse_raw_string());
}

Json Parser::_parse_array() {
    _get(); // consume '['

    Json::Array elements;

    _skip_whitespace();

    if (_consume(']')) {
        return Json(elements);
    }

    while (true) {
        elements.push_back(_parse_value());
        _skip_whitespace();

        if (_consume(']')) {
            break;
        }

        if (!_consume(',')) {
            throw invalid_argument("Json::parse: expected ',' or ']' in array");
        }
    }

    return Json(elements);
}

Json Parser::_parse_object() {
    _get(); // consume '{'

    Json::Object members;

    _skip_whitespace();

    if (_consume('}')) {
        return Json(members);
    }

    while (true) {
        _skip_whitespace();

        if (_peek() != '"') {
            throw invalid_argument("Json::parse: expected string key in object");
        }

        const auto key = _parse_raw_string();

        _skip_whitespace();

        if (!_consume(':')) {
            throw invalid_argument("Json::parse: expected ':' after key in object");
        }

        members[key] = _parse_value();
        _skip_whitespace();

        if (_consume('}')) {
            break;
        }

        if (!_consume(',')) {
            throw invalid_argument("Json::parse: expected ',' or '}' in object");
        }
    }

    return Json(members);
}

} // namespace

namespace types {

Json Json::parse(string_view input) {
    Parser parser(input);

    return parser.parse();
}

Json Json::parse_utf8(string_view input, const std::string& what) {
    if (!Converter::is_utf8(input)) {
        throw invalid_argument(what + " must be text in UTF-8");
    }

    return parse(input);
}

optional<Json> Json::try_parse(string_view input) {
    try {
        return parse(input);
    } catch (const invalid_argument& error) {
        // Refused: nothing says input is not JSON.
        lDebug << "Could not read JSON:" << error.what();
        return nullopt;
    }
}

Json::Json() noexcept
    : m_data(nullptr) {}

Json::Json(nullptr_t) noexcept
    : m_data(nullptr) {}

Json::Json(bool value) noexcept
    : m_data(value) {}

Json::Json(int value) noexcept
    : m_data(static_cast<int64_t>(value)) {}

// long and long long by name, as declared.
// NOLINTBEGIN(google-runtime-int)
Json::Json(long value) noexcept
    : m_data(static_cast<int64_t>(value)) {}

Json::Json(long long value) noexcept
    : m_data(static_cast<int64_t>(value)) {}
// NOLINTEND(google-runtime-int)

Json::Json(double value) noexcept
    : m_data(value) {}

Json::Json(const char* value)
    : m_data(std::string(value)) {}

Json::Json(std::string value)
    : m_data(std::move(value)) {}

Json::Json(string_view value)
    : m_data(std::string(value)) {}

Json::Json(Array value)
    : m_data(std::move(value)) {}

Json::Json(Object value)
    : m_data(std::move(value)) {}

Json::Json(initializer_list<Json> arguments) {
    if (0 == arguments.size()) {
        return;
    }

    // Unless every argument is a [key, value] pair, the Json is an array.
    const auto is_member = [](const Json& element) {
        return element.is_array() && 2 == element.array().size()
               && element.array().at(0).is_string();
    };

    if (!all_of(arguments.begin(), arguments.end(), is_member)) {
        m_data = Array(arguments.begin(), arguments.end());
        return;
    }

    Object members;

    for (const auto& element : arguments) {
        const auto& key_and_value = element.array();
        members.emplace(key_and_value.at(0).string(), key_and_value.at(1));
    }

    m_data = std::move(members);
}

Json::Type Json::type() const {
    return visit([](auto&& value) -> Type {
        using Kind = decay_t<decltype(value)>;

        if constexpr (is_same_v<Kind, nullptr_t>) {
            return Type::Null;
        }

        if constexpr (is_same_v<Kind, bool>) {
            return Type::Boolean;
        }

        if constexpr (is_same_v<Kind, int64_t>) {
            return Type::Integer;
        }

        if constexpr (is_same_v<Kind, double>) {
            return Type::Real;
        }

        if constexpr (is_same_v<Kind, std::string>) {
            return Type::String;
        }

        if constexpr (is_same_v<Kind, Array>) {
            return Type::Array;
        }

        if constexpr (is_same_v<Kind, Object>) {
            return Type::Object;
        }

        throw logic_error("Json: invalid internal variant state");
    }, m_data);
}

bool Json::is_null() const noexcept {
    return holds_alternative<nullptr_t>(m_data);
}

bool Json::is_boolean() const noexcept {
    return holds_alternative<bool>(m_data);
}

bool Json::is_number() const noexcept {
    return is_integer() || is_real();
}

bool Json::is_integer() const noexcept {
    return holds_alternative<int64_t>(m_data);
}

bool Json::is_real() const noexcept {
    return holds_alternative<double>(m_data);
}

bool Json::is_string() const noexcept {
    return holds_alternative<std::string>(m_data);
}

bool Json::is_array() const noexcept {
    return holds_alternative<Array>(m_data);
}

bool Json::is_object() const noexcept {
    return holds_alternative<Object>(m_data);
}

bool Json::boolean() const {
    if (const auto* value = get_if<bool>(&m_data)) {
        return *value;
    }

    throw domain_error("Json: value is not a boolean");
}

int64_t Json::integer() const {
    if (const auto* value = get_if<int64_t>(&m_data)) {
        return *value;
    }

    throw domain_error("Json: value is not an integer");
}

double Json::real() const {
    if (const auto* value = get_if<double>(&m_data)) {
        return *value;
    }

    if (const auto* value = get_if<int64_t>(&m_data)) {
        return static_cast<double>(*value);
    }

    throw domain_error("Json: value is not a number");
}

const std::string& Json::string() const {
    if (const auto* value = get_if<std::string>(&m_data)) {
        return *value;
    }

    throw domain_error("Json: value is not a string");
}

const Json::Array& Json::array() const {
    if (const auto* value = get_if<Array>(&m_data)) {
        return *value;
    }

    throw domain_error("Json: value is not an array");
}

const Json::Object& Json::object() const {
    if (const auto* value = get_if<Object>(&m_data)) {
        return *value;
    }

    throw domain_error("Json: value is not an object");
}

Json::Array& Json::array() {
    if (auto* value = get_if<Array>(&m_data)) {
        return *value;
    }

    throw domain_error("Json: value is not an array");
}

Json::Object& Json::object() {
    if (auto* value = get_if<Object>(&m_data)) {
        return *value;
    }

    throw domain_error("Json: value is not an object");
}

size_t Json::size() const {
    if (const auto* elements = get_if<Array>(&m_data)) {
        return elements->size();
    }

    if (const auto* members = get_if<Object>(&m_data)) {
        return members->size();
    }

    throw domain_error("Json: size() called on non-container type");
}

bool Json::empty() const {
    if (const auto* elements = get_if<Array>(&m_data)) {
        return elements->empty();
    }

    if (const auto* members = get_if<Object>(&m_data)) {
        return members->empty();
    }

    throw domain_error("Json: empty() called on non-container type");
}

bool Json::has(const std::string& key) const {
    if (const auto* members = get_if<Object>(&m_data)) {
        return members->find(key) != members->end();
    }

    return false;
}

const Json* Json::find(string_view key) const {
    const auto* const members = get_if<Object>(&m_data);

    if (nullptr == members) {
        return nullptr;
    }

    const auto member = members->find(std::string(key));

    return member == members->end() ? nullptr : &member->second;
}

const Json& Json::at(size_t index) const {
    if (!is_array()) {
        throw domain_error("Json: not an array");
    }

    return array().at(index);
}

Json& Json::at(size_t index) {
    if (!is_array()) {
        throw domain_error("Json: not an array");
    }

    return array().at(index);
}

const Json& Json::at(const std::string& key) const {
    if (!is_object()) {
        throw domain_error("Json: not an object");
    }

    const auto& members = object();
    const auto member = members.find(key);

    if (member == members.end()) {
        throw out_of_range("Json: key not found");
    }

    return member->second;
}

Json& Json::at(const std::string& key) {
    if (!is_object()) {
        throw domain_error("Json: not an object");
    }

    auto& members = object();
    const auto member = members.find(key);

    if (member == members.end()) {
        throw out_of_range("Json: key not found");
    }

    return member->second;
}

std::string Json::to_string(int indent) const {
    ostringstream out_stream;

    serialize(*this, out_stream, indent, 0);
    return out_stream.str();
}

std::string Json::to_ascii_string(int indent) const {
    // DEL is ASCII, but Python escapes it too.
    constexpr uint32_t first_escaped = 0x7F;
    // Only strings hold what is escaped here, so all of the text can be
    // escaped as one.
    const std::string text = to_string(indent);

    if (!Converter::is_utf8(text)) {
        throw domain_error("Json: a string that is not UTF-8 cannot be written in ASCII");
    }

    std::string ascii;
    size_t cursor = 0;

    while (cursor < text.size()) {
        const uint32_t code_point = Converter::next_code_point(text, cursor);

        if (code_point < first_escaped) {
            ascii += static_cast<char>(code_point);
        } else if (code_point < surrogate_pair_base) {
            append_escape(code_point, ascii);
        } else {
            constexpr uint32_t surrogate_mask = (1U << surrogate_bits) - 1;
            const uint32_t past_base = code_point - surrogate_pair_base;

            append_escape(high_surrogate_first + (past_base >> surrogate_bits), ascii);
            append_escape(low_surrogate_first + (past_base & surrogate_mask), ascii);
        }
    }

    return ascii;
}

std::string Json::to_file_text() const {
    constexpr int spaces_a_level = 2;

    return to_ascii_string(spaces_a_level) + '\n';
}

Json& Json::operator[](size_t index) {
    if (is_null()) {
        m_data = Array{};
    }

    auto& elements = array();

    if (index >= elements.size()) {
        elements.resize(index + 1);
    }

    return elements.at(index);
}

const Json& Json::operator[](size_t index) const {
    const auto& elements = array();

    if (index >= elements.size()) {
        throw out_of_range("Json: array index out of bounds");
    }

    return elements.at(index);
}

Json& Json::operator[](const std::string& key) {
    if (is_null()) {
        m_data = Object{};
    }

    return object()[key];
}

const Json& Json::operator[](const std::string& key) const {
    const auto& members = object();
    const auto member = members.find(key);

    if (member == members.end()) {
        throw out_of_range("Json: key not found: " + key);
    }

    return member->second;
}

bool operator==(const Json& left, const Json& right) {
    return left.m_data == right.m_data;
}

bool operator!=(const Json& left, const Json& right) {
    return !(left == right);
}

ostream& operator<<(ostream& out_stream, const Json& value) {
    return out_stream << value.to_string();
}

istream& operator>>(istream& in_stream, Json& value) {
    ostringstream text;

    text << in_stream.rdbuf();

    try {
        value = Json::parse(text.str());
    } catch (const invalid_argument& error) {
        lDebug << "Could not read JSON:" << error.what();
        in_stream.setstate(ios_base::failbit);
    }

    return in_stream;
}

Json operator""_json(const char* text, size_t length) {
    return Json::parse(string_view(text, length));
}

} // namespace types
