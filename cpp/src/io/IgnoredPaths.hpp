#pragma once

#include <cstdint>
#include <filesystem>
#include <set>
#include <utility>
#include <vector>

namespace io {

// Paths treated as though they were not there, as the node's own directories
// are when it backs a folder up. Each is known by the file it is and not by its
// name, so that no symlink or other spelling reaches it.
class IgnoredPaths {
public:
    // Symlinks are followed. A path that names nothing is left out. Throws
    // std::system_error for one that cannot be looked at.
    explicit IgnoredPaths(const std::vector<std::filesystem::path>& paths);

    // Whether item is one of the paths, but not whether it lies within one. A
    // symlink is not followed. Throws std::system_error when item cannot be
    // looked at.
    [[nodiscard]] bool includes(const std::filesystem::path& item) const;

    // Throws std::system_error when folder is one of the paths or lies within
    // one, symlinks followed and whether or not it exists, or when that
    // cannot be told.
    void check(const std::filesystem::path& folder) const;

private:
    using Identity = std::pair<std::uintmax_t, std::uintmax_t>;

    std::set<Identity> m_identities;
};

} // namespace io
