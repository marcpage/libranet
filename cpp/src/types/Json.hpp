#pragma once

#include <cctype>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <iostream>
#include <map>
#include <optional>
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
    // As parse(), which takes any bytes in a string, but also throws, naming
    // input as what, for input that is not UTF-8, as no answer could show it.
    [[nodiscard]] static Json parse_utf8(std::string_view input, const std::string& what);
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

    [[nodiscard]] std::string to_string(int indent = -1) const;
    // As to_string(), with each character beyond ASCII, and DEL, as a \u
    // escape, as Python's json.dumps writes it. Throws std::domain_error for a
    // string that is not UTF-8, which has no characters to escape.
    [[nodiscard]] std::string to_ascii_string(int indent = -1) const;
    // As to_ascii_string(), indented by two spaces a level and ending in a
    // newline, for a file an operator may read.
    [[nodiscard]] std::string to_file_text() const;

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

    VariantType m_data;
};

Json operator""_json(const char* text, std::size_t length);

} // namespace types
