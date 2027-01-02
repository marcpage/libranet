#pragma once

#include <string>

#include "Identifier.hpp"

namespace storage {

// Content the node will not hold from now on (HttpApi §5.5).
struct DataShunned {
    static constexpr auto name = "data.shunned";

    // A plain struct, but for its conversion to text, which makes the check
    // take it for a class.
    // NOLINTBEGIN(*-non-private-member-variables-in-classes)
    Identifier identifier;
    // NOLINTEND(*-non-private-member-variables-in-classes)

    explicit operator std::string() const;
};

inline DataShunned::operator std::string() const {
    return identifier.to_string();
}

} // namespace storage
