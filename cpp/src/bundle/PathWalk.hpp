#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <variant>

#include "Layers.hpp"

namespace bundle {

// Follows a path through a directory bundle's entries, and not on disk, as
// POSIX does: a symlink's target is from the directory the link is in, and
// ".." climbs from wherever the path has got to (BundleSpecification §3.1).
class PathWalk {
public:
    // Why a path leads to no file or directory. A walk ends at the first.
    enum class DeadEnd : std::uint8_t {
        Outside,       // It climbs out of the bundle
        TooManyLinks,  // As a loop does
        TargetTooLong, // Of a symlink it follows
        BeneathFile,   // It goes on past a file
        NotFound,      // Nothing is at a step of it, or beneath that
    };

    // What a step that is not in the bundle is taken for. A directory restored
    // into may hold more than its bundle, so to know whether a symlink could
    // ever lead out of it, take such a step for a directory.
    enum class Unlisted : std::uint8_t {
        Nothing,
        Directory,
    };

    // The path of the file or directory reached, free of symlinks and empty
    // for the root, or why none was.
    using Result = std::variant<std::string, DeadEnd>;

    // From the root, which an empty path names. Throws std::invalid_argument
    // for a path with a NUL.
    [[nodiscard]] static Result follow(const Layers::Entries& entries, std::string_view path,
                                       Unlisted unlisted = Unlisted::Nothing);

    PathWalk() = delete;
    ~PathWalk() = delete;
    PathWalk(const PathWalk&) = delete;
    PathWalk& operator=(const PathWalk&) = delete;
    PathWalk(PathWalk&&) = delete;
    PathWalk& operator=(PathWalk&&) = delete;
};

} // namespace bundle
