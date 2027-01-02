#pragma once

#include <string>
#include <string_view>

#include "drop/Target.hpp"

namespace people {

// A person's username, normalized, so that "Alice" and "alice" are one
// (HttpApi §11.3).
class Username {
public:
    // As it was typed: normalizes it. Throws std::invalid_argument, saying why
    // but not giving the username, for text that is not UTF-8, or that leaves
    // no characters, more than 64, or a control character.
    [[nodiscard]] static Username parse(std::string_view text);

    [[nodiscard]] const std::string& to_string() const noexcept;
    // Where this username's identity blocks are kept.
    [[nodiscard]] drop::Target drop_target() const;

private:
    std::string m_text;

    explicit Username(std::string text);
};

} // namespace people
