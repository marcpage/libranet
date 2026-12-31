#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <variant>

#include "Layers.hpp"

namespace bundle {

// Follows a path through a directory bundle's entries as POSIX does: a
// symlink's target is from the directory the link is in, and ".." climbs from
// wherever the path has got to (BundleSpecification §3.1). Nothing is followed
// on disk.
class PathWalk {
public:
    // Why a path leads to no file or directory. A walk ends at the first of
    // these it meets.
    enum class DeadEnd : std::uint8_t {
        Outside,       // It climbs out of the bundle
        TooManyLinks,  // As a loop does
        TargetTooLong, // Of a symlink it follows
        BeneathFile,   // It goes on past a file
        NotFound,      // Nothing is at a step of it, or beneath that
    };

    // What a step that no entry is at, or beneath, is taken for. A directory
    // restored into may hold what its bundle does not, so whether a symlink
    // may ever lead out of it is known only by taking such a step for a
    // directory.
    enum class Unlisted : std::uint8_t {
        Nothing,
        Directory,
    };

    // The path of the file or directory reached, by way of no symlink, the
    // root's being empty; or why none was.
    using Result = std::variant<std::string, DeadEnd>;

    // Follows path, empty for the root, from the root. Throws
    // std::invalid_argument for a path with a NUL.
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
