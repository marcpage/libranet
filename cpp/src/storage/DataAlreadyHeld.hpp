#pragma once

#include <string>

#include "Identifier.hpp"

namespace storage {

// Content received that was held already, so it was not stored again.
struct DataAlreadyHeld {
    static constexpr auto name = "data.already_held";

    // A plain struct, but for its conversion to text, which makes the check
    // take it for a class.
    // NOLINTBEGIN(*-non-private-member-variables-in-classes)
    Identifier identifier;
    // NOLINTEND(*-non-private-member-variables-in-classes)

    explicit operator std::string() const;
};

inline DataAlreadyHeld::operator std::string() const {
    return identifier.to_string();
}

} // namespace storage
