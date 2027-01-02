#include "IgnoredPaths.hpp"

#include <algorithm>
#include <filesystem>
#include <system_error>
#include <utility>
#include <vector>

#include "PathInfo.hpp"

using std::any_of;
using std::errc;
using std::make_error_code;
using std::system_error;
using std::vector;
using std::filesystem::absolute;
using std::filesystem::canonical;
using std::filesystem::exists;
using std::filesystem::path;
using std::filesystem::weakly_canonical;

namespace io {

IgnoredPaths::IgnoredPaths(const vector<path>& paths) {
    for (const auto& ignored : paths) {
        if (!exists(ignored)) {
            continue;
        }

        PathInfo info(canonical(ignored));

        // Looked at now, so that it is known even once it is renamed. It is
        // not the same as itself if it has gone.
        if (info.same_as(info)) {
            m_paths.push_back(std::move(info));
        }
    }
}

bool IgnoredPaths::includes(const PathInfo& item) const {
    return any_of(m_paths.begin(), m_paths.end(),
                  [&item](const PathInfo& ignored) { return ignored.same_as(item); });
}

void IgnoredPaths::check_not_ignored(const path& folder) const {
    // Made absolute first, since a relative path may be left relative when
    // its first name is not there yet, and so without the folders above it.
    auto place = weakly_canonical(absolute(folder));
    auto is_root = false;

    while (!is_root) {
        if (includes(PathInfo(place))) {
            throw system_error(make_error_code(errc::no_such_file_or_directory),
                               "Is or lies within an ignored path: " + folder.string());
        }

        const auto parent = place.parent_path();

        is_root = parent == place;
        place = parent;
    }
}

} // namespace io
