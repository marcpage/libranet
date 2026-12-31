#include "IgnoredPaths.hpp"

#include <cerrno>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <sys/stat.h>
#include <system_error>
#include <utility>
#include <vector>

using std::errc;
using std::generic_category;
using std::make_error_code;
using std::nullopt;
using std::optional;
using std::pair;
using std::system_error;
using std::uintmax_t;
using std::vector;
using std::filesystem::absolute;
using std::filesystem::path;
using std::filesystem::weakly_canonical;

namespace {

using Identity = pair<uintmax_t, uintmax_t>;

// Which file is at file, however it is named, or nothing if none is. look_at
// is ::stat, or ::lstat to not follow a symlink. Throws system_error when it
// cannot be looked at.
optional<Identity> identity_of(const path& file, int (*look_at)(const char*, struct stat*)) {
    struct stat status{};

    if (0 == look_at(file.c_str(), &status)) {
        return Identity(status.st_dev, status.st_ino);
    }

    if (ENOENT == errno || ENOTDIR == errno) {
        return nullopt;
    }

    throw system_error(errno, generic_category(), "Cannot look at " + file.string());
}

} // namespace

namespace io {

IgnoredPaths::IgnoredPaths(const vector<path>& paths) {
    for (const auto& ignored : paths) {
        const auto identity = identity_of(ignored, ::stat);

        if (identity) {
            m_identities.insert(*identity);
        }
    }
}

bool IgnoredPaths::includes(const path& item) const {
    const auto identity = identity_of(item, ::lstat);

    return identity && m_identities.count(*identity) > 0;
}

void IgnoredPaths::check(const path& folder) const {
    // Made absolute first, since a relative path may be left relative when
    // its first name is not there yet, and so without the folders above it.
    auto place = weakly_canonical(absolute(folder));
    auto is_root = false;

    while (!is_root) {
        if (includes(place)) {
            throw system_error(make_error_code(errc::no_such_file_or_directory),
                               "Is or lies within an ignored path: " + folder.string());
        }

        const auto parent = place.parent_path();

        is_root = parent == place;
        place = parent;
    }
}

} // namespace io
