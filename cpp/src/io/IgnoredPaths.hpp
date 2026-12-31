#pragma once

#include <filesystem>
#include <set>
#include <sys/stat.h>
#include <sys/types.h>
#include <utility>
#include <vector>

namespace io {

// Paths treated as though they were not there, as the node's own directories
// are when it backs a folder up. Each is known by its device and inode, so
// that no symlink or other spelling reaches it.
class IgnoredPaths {
public:
    // Symlinks are followed. A path that names nothing is left out. Throws
    // std::system_error for one that cannot be looked at.
    explicit IgnoredPaths(const std::vector<std::filesystem::path>& paths);

    // Whether what status describes is one of the paths, but not whether it
    // lies within one.
    [[nodiscard]] bool includes(const struct stat& status) const;

    // Throws std::system_error when folder is one of the paths or lies within
    // one, symlinks followed and whether or not it exists, or when that
    // cannot be told.
    void check(const std::filesystem::path& folder) const;

private:
    using Identity = std::pair<dev_t, ino_t>;

    std::set<Identity> m_identities;
};

} // namespace io
