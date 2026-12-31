#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "IReader.hpp"
#include "IgnoredPaths.hpp"
#include "PathInfo.hpp"

namespace io {

// Every path beneath a folder, one at a time, each folder before what is in it
// and otherwise by name. No symlink is followed but the folder itself, and no
// file is held open between two paths.
class DirectoryWalk {
public:
    struct Item {
        // From the folder, with "/" between names, which may not be UTF-8.
        std::string path;
        PathInfo info;
        // Empty but for a symlink.
        std::string target;
        // Why it could not be looked at or, for a folder, listed. None when it
        // was.
        std::optional<std::string> problem;
    };

    // Opens a file the walk gave. Throws std::system_error when it cannot, or
    // when what is there now is not a regular file. Reading throws it too.
    [[nodiscard]] static IReader::Ptr open(const PathInfo& file);

    // What is ignored is passed over, with all that is in it. Throws
    // std::system_error when folder cannot be listed, or is or lies within
    // what is ignored.
    DirectoryWalk(const std::filesystem::path& folder, IgnoredPaths ignored);

    // None once every path has been given.
    [[nodiscard]] std::optional<Item> next();

private:
    // What is still to be given of a folder.
    struct Listing {
        std::filesystem::path folder;
        // Its path from the folder walked, with "/" after it.
        std::string prefix;
        // Last first.
        std::vector<std::string> names;
    };

    IgnoredPaths m_ignored;
    // The folders the walk is in, the innermost last.
    std::vector<Listing> m_listings;

    void _look_at(Item& item);
};

} // namespace io
