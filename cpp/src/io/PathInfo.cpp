#include "PathInfo.hpp"

#include <cerrno>
#include <filesystem>
#include <memory>
#include <optional>
#include <sys/stat.h>
#include <sys/types.h>
#include <system_error>
#include <utility>

using std::generic_category;
using std::make_unique;
using std::nullopt;
using std::optional;
using std::pair;
using std::system_error;
using std::unique_ptr;
using std::filesystem::path;

namespace {

// A device, and an inode on it: which file a file is, whatever its name.
using Identity = pair<dev_t, ino_t>;

// Nothing if file names nothing. Throws system_error when it cannot be looked
// at.
optional<Identity> identity_of(const path& file) {
    struct stat status{};

    if (0 == ::lstat(file.c_str(), &status)) {
        return Identity(status.st_dev, status.st_ino);
    }

    if (ENOENT == errno || ENOTDIR == errno) {
        return nullopt;
    }

    throw system_error(errno, generic_category(), "Cannot look at " + file.string());
}

} // namespace

namespace io {

// What has been found out about a path.
class PathInfo::Data {
public:
    // Looked for when first asked for, and until there is one. file is the
    // path as it is now, since what was found is of no use once it changes.
    [[nodiscard]] const optional<Identity>& identity(const path& file) {
        if (!m_identity || m_file != file) {
            m_identity = identity_of(file);
            m_file = file;
        }

        return m_identity;
    }

private:
    path m_file;
    optional<Identity> m_identity;
};

PathInfo::PathInfo(std::filesystem::path file)
    : std::filesystem::path(std::move(file)) {}

PathInfo::~PathInfo() = default;

PathInfo::PathInfo(const PathInfo& other)
    : std::filesystem::path(other)
    , m_data(other.m_data ? make_unique<Data>(*other.m_data) : nullptr) {}

PathInfo& PathInfo::operator=(const PathInfo& other) {
    if (this != &other) {
        *this = PathInfo(other);
    }

    return *this;
}

PathInfo::PathInfo(PathInfo&& other) noexcept = default;

PathInfo& PathInfo::operator=(PathInfo&& other) noexcept = default;

bool PathInfo::same_as(const PathInfo& other) const {
    const auto& identity = _data().identity(*this);
    const auto& other_identity = other._data().identity(other);

    return identity && identity == other_identity;
}

PathInfo::Data& PathInfo::_data() const {
    if (!m_data) {
        m_data = make_unique<Data>();
    }

    return *m_data;
}

} // namespace io
