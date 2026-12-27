#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>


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
    Members m_members;
};

} // namespace http
