#pragma once

#include <cctype>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <iostream>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace types {

class Json {
public:
    enum class Type : std::uint8_t {
        Null,
        Boolean,
        Integer,
        Real,
        String,
        Array,
        Object,
    };

    using Array = std::vector<Json>;
    using Object = std::map<std::string, Json>;

    // Throws std::invalid_argument for input that is not JSON.
    [[nodiscard]] static Json parse(std::string_view input);
    // As parse(), but nothing for input that is not JSON.
    [[nodiscard]] static std::optional<Json> try_parse(std::string_view input);

    Json() noexcept;
    // Implicit, so that initializer lists such as {{"age", 30}, {"tags", {"a",
    // "b"}}} work. long and long long are taken by name, as std::int64_t is
    // one on Linux and the other on macOS.
    // NOLINTBEGIN(*-explicit-constructor,google-runtime-int)
    // cppcheck-suppress-begin noExplicitConstructor
    Json(std::nullptr_t) noexcept;
    Json(bool value) noexcept;
    Json(int value) noexcept;
    Json(long value) noexcept;
    Json(long long value) noexcept;
    Json(double value) noexcept;
    Json(const char* value);
    Json(std::string value);
    explicit Json(std::string_view value);
    Json(Array value);
    Json(Object value);
    // cppcheck-suppress-end noExplicitConstructor
    // NOLINTEND(*-explicit-constructor,google-runtime-int)
    Json(std::initializer_list<Json> arguments);

    [[nodiscard]] Type type() const;
    [[nodiscard]] bool is_null() const noexcept;
    [[nodiscard]] bool is_boolean() const noexcept;
    [[nodiscard]] bool is_number() const noexcept;
    [[nodiscard]] bool is_integer() const noexcept;
    [[nodiscard]] bool is_real() const noexcept;
    [[nodiscard]] bool is_string() const noexcept;
    [[nodiscard]] bool is_array() const noexcept;
    [[nodiscard]] bool is_object() const noexcept;

    [[nodiscard]] bool boolean() const;
    [[nodiscard]] std::int64_t integer() const;
    [[nodiscard]] double real() const;
    [[nodiscard]] const std::string& string() const;
    [[nodiscard]] const Array& array() const;
    [[nodiscard]] const Object& object() const;

    Array& array();
    Object& object();

    [[nodiscard]] std::size_t size() const;
    [[nodiscard]] bool empty() const;
    [[nodiscard]] bool has(const std::string& key) const;
    // The member named key, or null when there is none or this is not an
    // object.
    [[nodiscard]] const Json* find(std::string_view key) const;

    [[nodiscard]] const Json& at(std::size_t index) const;
    Json& at(std::size_t index);
    [[nodiscard]] const Json& at(const std::string& key) const;
    Json& at(const std::string& key);

    [[nodiscard]] std::string dump(int indent = -1) const;
    // As dump(), with each character beyond ASCII, and DEL, as a \u escape,
    // as Python's json.dumps writes it. Throws std::domain_error for a string
    // that is not UTF-8, which has no characters to escape.
    [[nodiscard]] std::string dump_ascii(int indent = -1) const;

    Json& operator[](std::size_t index);
    const Json& operator[](std::size_t index) const;
    Json& operator[](const std::string& key);
    const Json& operator[](const std::string& key) const;

    friend bool operator==(const Json& left, const Json& right);
    friend bool operator!=(const Json& left, const Json& right);
    friend std::ostream& operator<<(std::ostream& out_stream, const Json& value);
    friend std::istream& operator>>(std::istream& in_stream, Json& value);

private:
    using VariantType = std::variant<
        std::nullptr_t,
        bool,
        std::int64_t,
        double,
        std::string,
        Array,
        Object>;

    class Parser {
    public:
        explicit Parser(std::string_view input) noexcept;
        Json parse();

    private:
        // Arrays and objects may hold each other this deep, and no deeper:
        // each level parsed takes stack, and the input may come from anyone.
        static constexpr std::size_t max_depth = 128;

        std::string_view m_input;
        std::size_t m_cursor = 0;
        std::size_t m_depth = 0;

        void _skip_whitespace() noexcept;
        [[nodiscard]] char _peek() const noexcept;
        char _get();
        bool _consume(char expected) noexcept;
        bool _skip_digits() noexcept;
        std::uint32_t _parse_code_point();

        Json _parse_value();
        Json _parse_null();
        Json _parse_boolean();
        Json _parse_number();
        Json _parse_string_value();
        std::string _parse_raw_string();
        Json _parse_array();
        Json _parse_object();
    };

    // A character beyond U+FFFF is escaped as two UTF-16 surrogates, a high
    // one and then a low one, each holding ten bits of what is past
    // surrogate_pair_base (RFC 8259, section 7).
    static constexpr std::uint32_t high_surrogate_first = 0xD800;
    static constexpr std::uint32_t low_surrogate_first = 0xDC00;
    static constexpr std::uint32_t surrogate_pair_base = 0x10000;
    static constexpr unsigned int surrogate_bits = 10;

    VariantType m_data;

    static bool _is_digit(char character);
    static void _serialize_array(const Array& elements, std::ostringstream& out_stream,
                                 int indent, int current_indent);
    static void _serialize_object(const Object& members, std::ostringstream& out_stream,
                                  int indent, int current_indent);
    static void _serialize(const Json& json, std::ostringstream& out_stream,
                           int indent, int current_indent);
    static void _escape_string(const std::string& text, std::ostringstream& out_stream);
    static void _write_real(double value, std::ostringstream& out_stream);
    static void _append_escape(std::uint32_t code_unit, std::string& text);
};

Json operator""_json(const char* text, std::size_t length);

} // namespace types
