#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "IReader.hpp"
#include "IgnoredPaths.hpp"
#include "PathInfo.hpp"

namespace io {

// Every path beneath a folder, each folder before what is in it, and otherwise
// by name. No symlink is followed but the folder itself.
class DirectoryWalk {
public:
    struct Item {
        // From the folder, with "/" between names. May not be UTF-8.
        std::string path;
        PathInfo info;
        // Of a symlink.
        std::string target;
        // Why it could not be looked at or, for a folder, listed.
        std::optional<std::string> problem;
    };

    // Opens a file the walk gave. This, and reading, throw std::system_error
    // when it cannot be read, or is no longer a regular file.
    [[nodiscard]] static IReader::Ptr open(const PathInfo& file);

    // Throws std::system_error when folder cannot be listed, or is or lies
    // within what is ignored.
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
