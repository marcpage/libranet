#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "Tokens.hpp"
#include "types/Constants.hpp"

namespace http {

// A structured field dictionary (RFC 9651), as Signature-Input, Signature, and
// Content-Digest are, without decimals, dates, or display strings. It holds no
// more members, inner list items, and parameters than RFC 9651 asks a parser
// to take.
class StructuredField {
public:
    // Text written bare, where a string is quoted (RFC 9651 §3.3.4).
    struct Token {
        std::string text;

        friend bool operator==(const Token& left, const Token& right);
        friend bool operator!=(const Token& left, const Token& right);
    };

    using Bytes = std::vector<std::byte>;
    // An item's value (RFC 9651 §3.3).
    using Value = std::variant<std::int64_t, std::string, Token, Bytes, bool>;
    // The parameters of an item or an inner list, in order (RFC 9651 §3.1.2).
    using Parameters = std::vector<std::pair<std::string, Value>>;

    // A value, with its parameters (RFC 9651 §3.3).
    struct Item {
        Value value;
        Parameters parameters;

        friend bool operator==(const Item& left, const Item& right);
        friend bool operator!=(const Item& left, const Item& right);
    };

    // With parameters of the list's own (RFC 9651 §3.1.1).
    // NOLINTBEGIN(*-non-private-member-variables-in-classes)
    struct InnerList {
        std::vector<Item> items;
        Parameters parameters;

        // Whether one of the items is the string text, whatever its
        // parameters.
        [[nodiscard]] bool has(std::string_view text) const;
        // The value of the list's own parameter key, if it has it.
        [[nodiscard]] std::optional<Value> parameter(std::string_view key) const;

        friend bool operator==(const InnerList& left, const InnerList& right);
        friend bool operator!=(const InnerList& left, const InnerList& right);
    };
    // NOLINTEND(*-non-private-member-variables-in-classes)

    // What a key of the dictionary names (RFC 9651 §3.2).
    using Member = std::variant<Item, InnerList>;
    using Members = std::vector<std::pair<std::string, Member>>;

    // Its lines joined with commas, as RFC 9651 §4.2 reads a dictionary. A key
    // given twice keeps its first place and its last member. Throws
    // std::invalid_argument for text that is not a dictionary this can hold.
    [[nodiscard]] static StructuredField parse(std::string_view text);

    [[nodiscard]] const Members& members() const noexcept;
    [[nodiscard]] std::optional<Member> member(std::string_view key) const;
    // In the place key has, or after the other keys. Throws
    // std::invalid_argument for what RFC 9651 cannot write, a parameter's key
    // given twice, or more than this holds.
    void set(std::string key, Member value);

    // As RFC 9651 §4.1.2 writes it: empty when the field is not to be sent.
    [[nodiscard]] std::string to_string() const;

    friend bool operator==(const StructuredField& left, const StructuredField& right);
    friend bool operator!=(const StructuredField& left, const StructuredField& right);

private:
    // How a key or a token is spelled: the characters it may start with, and
    // those that may follow, which are rest and more together.
    struct Spelling {
        std::string_view first;
        std::string_view rest;
        std::string_view more;
    };

    // Reads the dictionary RFC 9651 §4.2.2 gives, from the start of a field's
    // value.
    class Parser {
    public:
        explicit Parser(std::string_view input) noexcept;
        [[nodiscard]] StructuredField parse();

    private:
        std::string_view m_input;
        std::size_t m_cursor = 0;

        [[nodiscard]] bool _at_end() const noexcept;
        [[nodiscard]] char _peek() const;
        char _get();
        bool _consume(char expected);
        void _expect(char expected);
        void _skip_spaces();
        void _skip_whitespace();
        std::string_view _take_while(std::string_view characters, std::string_view more = {});

        std::string _parse_key();
        Member _parse_member();
        InnerList _parse_inner_list();
        Item _parse_item();
        Parameters _parse_parameters();
        Value _parse_bare_item();
        std::int64_t _parse_integer();
        std::string _parse_string();
        Token _parse_token();
        Bytes _parse_bytes();
        bool _parse_boolean();
    };

    // RFC 9651 §3.1.2: lcalpha or "*", then lcalpha, DIGIT, "_", "-", ".",
    // or "*".
    static constexpr Spelling key_spelling{
        "abcdefghijklmnopqrstuvwxyz*",
        "abcdefghijklmnopqrstuvwxyz0123456789",
        "_-.*",
    };
    // RFC 9651 §3.3.4: ALPHA or "*", then tchar (RFC 9110 §5.6.2), ":", or
    // "/".
    static constexpr Spelling token_spelling{
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz*",
        Tokens::characters,
        ":/",
    };
    // RFC 9651 §3.3.5: base64's alphabet, with its padding.
    static constexpr std::string_view base64_characters = "ABCDEFGHIJKLMNOPQRSTUVWXYZ"
                                                          "abcdefghijklmnopqrstuvwxyz0123456789+/=";
    // Base64 is written in groups of 4 characters, which RFC 9651 §4.2.7 lets
    // a byte sequence leave unpadded.
    static constexpr std::size_t base64_group_size = 4;

    // RFC 9651 §3.3.1: an integer has at most 15 digits.
    static constexpr std::size_t max_integer_digits = 15;
    static constexpr std::int64_t max_integer = 999'999'999'999'999;
    static constexpr std::int64_t decimal_base = 10;
    // The fewest RFC 9651 lets a parser take (§3.2, §3.1.1, §3.1.2).
    static constexpr std::size_t max_members = 1 * types::Kilobyte;
    static constexpr std::size_t max_inner_list_items = 256;
    static constexpr std::size_t max_parameters = 256;

    Members m_members;

    [[nodiscard]] static bool _is_one_of(std::string_view characters, char character) noexcept;
    [[nodiscard]] static bool _is_spelled(std::string_view text, const Spelling& spelling);
    [[nodiscard]] static bool _is_printable(char character) noexcept;
    [[nodiscard]] static bool _is_true(const Value& value) noexcept;
    [[nodiscard]] static Bytes _decode(std::string_view base64);

    template<typename Type>
    static void _put(std::vector<std::pair<std::string, Type>>& entries, std::string key,
                     Type value, std::size_t max_entries);

    static void _check_key(std::string_view key);
    static void _check_value(const Value& value);
    static void _check_parameters(const Parameters& parameters);
    static void _check_item(const Item& item);
    static void _check_member(const Member& value);

    static void _write_member(const Member& value, std::string& text);
    static void _write_inner_list(const InnerList& list, std::string& text);
    static void _write_item(const Item& item, std::string& text);
    static void _write_parameters(const Parameters& parameters, std::string& text);
    static void _write_value(const Value& value, std::string& text);
    static void _write_string(std::string_view value, std::string& text);
};

} // namespace http
