#pragma once

#include <filesystem>
#include <vector>

#include "PathInfo.hpp"

namespace io {

// Paths treated as though they were not there, as the node's own are in a
// backup. Each is known by the file it is, not its name, so that no symlink or
// other spelling gets round it.
class IgnoredPaths {
public:
    // Symlinks are followed. A path that names nothing is left out. Throws
    // std::system_error for one that cannot be looked at.
    explicit IgnoredPaths(const std::vector<std::filesystem::path>& paths);

    // Whether item is itself one of the paths, and not only within one. A
    // symlink is not followed. Throws std::system_error when item cannot be
    // looked at.
    [[nodiscard]] bool includes(const PathInfo& item) const;

    // Throws std::system_error when folder is or lies within one of the paths,
    // or that cannot be told. Symlinks are followed. folder need not exist.
    void check_not_ignored(const std::filesystem::path& folder) const;

private:
    std::vector<PathInfo> m_paths;
};

} // namespace io
