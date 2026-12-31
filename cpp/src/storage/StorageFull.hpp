#pragma once

#include <string>

namespace storage {

// Whether one more object, as large as one may be, would take the node over
// one of its storage limits (HighLevelDesign §4.5).
struct StorageFull {
    static constexpr auto name = "storage.full";

    // A plain struct, but for its conversion to text, which makes the check
    // take it for a class.
    // NOLINTBEGIN(*-non-private-member-variables-in-classes)
    bool full = false;
    // NOLINTEND(*-non-private-member-variables-in-classes)

    explicit operator std::string() const;
};

inline StorageFull::operator std::string() const {
    return full ? "full" : "not full";
}

} // namespace storage
