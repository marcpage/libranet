#include "IgnoredPaths.hpp"

#include <cerrno>
#include <filesystem>
#include <optional>
#include <sys/stat.h>
#include <system_error>
#include <vector>

using std::errc;
using std::generic_category;
using std::make_error_code;
using std::nullopt;
using std::optional;
using std::system_error;
using std::vector;
using std::filesystem::absolute;
using std::filesystem::path;
using std::filesystem::weakly_canonical;

namespace {

// What file names, symlinks followed, or nothing if it names nothing. Throws
// system_error when it cannot be looked at.
optional<struct stat> status_of(const path& file) {
    struct stat status{};

    if (0 == ::stat(file.c_str(), &status)) {
        return status;
    }

    if (ENOENT == errno || ENOTDIR == errno) {
        return nullopt;
    }

    throw system_error(errno, generic_category(), "stat: " + file.string());
}

} // namespace

namespace io {

IgnoredPaths::IgnoredPaths(const vector<path>& paths) {
    for (const auto& ignored : paths) {
        const auto status = status_of(ignored);

        if (status) {
            m_identities.emplace(status->st_dev, status->st_ino);
        }
    }
}

bool IgnoredPaths::includes(const struct stat& status) const {
    return m_identities.count({status.st_dev, status.st_ino}) > 0;
}

void IgnoredPaths::check(const path& folder) const {
    // Made absolute first, since a relative path may be left relative when
    // its first name is not there yet, and so without the folders above it.
    auto place = weakly_canonical(absolute(folder));
    auto is_root = false;

    while (!is_root) {
        const auto status = status_of(place);

        if (status && includes(*status)) {
            throw system_error(make_error_code(errc::no_such_file_or_directory),
                               "Is or lies within an ignored path: " + folder.string());
        }

        const auto parent = place.parent_path();

        is_root = parent == place;
        place = parent;
    }
}

} // namespace io
