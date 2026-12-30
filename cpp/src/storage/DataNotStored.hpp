#pragma once

#include <string>

#include "Identifier.hpp"

namespace storage {

// Content that could not be written to disk, as when the disk is full.
struct DataNotStored {
    static constexpr auto name = "data.not_stored";

    // A plain struct, but for its conversion to text, which makes the check
    // take it for a class.
    // NOLINTBEGIN(*-non-private-member-variables-in-classes)
    Identifier identifier;
    // NOLINTEND(*-non-private-member-variables-in-classes)

    explicit operator std::string() const;
};

inline DataNotStored::operator std::string() const {
    return identifier.to_string();
}

} // namespace storage
