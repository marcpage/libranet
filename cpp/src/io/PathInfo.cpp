#include "PathInfo.hpp"

#include <cerrno>
#include <chrono>
#include <cstdint>
#include <ctime>
#include <filesystem>
#include <memory>
#include <optional>
#include <sys/stat.h>
#include <system_error>
#include <utility>

#include "types/Constants.hpp"

#if __APPLE__
#include <cmath>
#endif

using io::PathInfo;
using std::generic_category;
using std::int64_t;
using std::make_unique;
using std::nullopt;
using std::optional;
using std::system_error;
using std::uint64_t;
using std::unique_ptr;
using std::chrono::floor;
using std::chrono::microseconds;
using std::chrono::nanoseconds;
using std::chrono::seconds;
using std::filesystem::path;
using types::start_of_year_10000;

namespace {

// What lstat() says of file, or nothing if file names nothing. Throws
// system_error when it cannot be looked at.
optional<struct stat> status_of(const path& file) {
    struct stat status{};

    if (0 == ::lstat(file.c_str(), &status)) {
        return status;
    }

    if (ENOENT == errno || ENOTDIR == errno) {
        return nullopt;
    }

    throw system_error(errno, generic_category(), "Cannot look at " + file.string());
}

PathInfo::Kind kind_of(const struct stat& status) {
    switch (status.st_mode & S_IFMT) {
        case S_IFREG:
            return PathInfo::Kind::File;
        case S_IFDIR:
            return PathInfo::Kind::Directory;
        case S_IFLNK:
            return PathInfo::Kind::Symlink;
        default:
            return PathInfo::Kind::Other;
    }
}

// Whether when is in the years 1 to 9999, as a timestamp can say. A file may
// be given a time so far outside them that its microseconds overflow.
bool is_in_timestamp_range(const timespec& when) {
    constexpr int64_t start_of_year_1 = -62'135'596'800;

    return when.tv_sec >= start_of_year_1 && when.tv_sec < start_of_year_10000;
}

// When, cut to the microsecond towards the past, as the Python node records
// when a file was modified.
optional<PathInfo::Time> to_microseconds(const timespec& when) {
    if (!is_in_timestamp_range(when)) {
        return nullopt;
    }

    return PathInfo::Time(seconds(when.tv_sec) + floor<microseconds>(nanoseconds(when.tv_nsec)));
}

#if __APPLE__
timespec modified_of(const struct stat& status) {
    return status.st_mtimespec;
}

// Rounded in floating point, a half to even, as the Python node does it: it
// must record the same time, though a double holds this one inexactly.
optional<PathInfo::Time> created_of(const struct stat& status) {
    constexpr double seconds_per_nanosecond = 1e-9;
    constexpr double microseconds_per_second = 1e6;
    const auto& when = status.st_birthtimespec;

    if (!is_in_timestamp_range(when)) {
        return nullopt;
    }

    const auto in_seconds = static_cast<double>(when.tv_sec)
                            + (seconds_per_nanosecond * static_cast<double>(when.tv_nsec));

    return PathInfo::Time(
        microseconds(static_cast<int64_t>(std::nearbyint(in_seconds * microseconds_per_second))));
}
#else
timespec modified_of(const struct stat& status) {
    return status.st_mtim;
}

// The Python node records none on Linux, so that neither does this.
optional<PathInfo::Time> created_of(const struct stat& /*status*/) {
    return nullopt;
}
#endif // __APPLE__

} // namespace

namespace io {

// What has been found out about a path.
class PathInfo::Data {
public:
    Data() = default;

    explicit Data(const struct stat& status)
        : m_status(status) {}

    // Looked for when first asked for, and until there is one.
    [[nodiscard]] const optional<struct stat>& status(const std::filesystem::path& file) {
        if (!m_status) {
            m_status = status_of(file);
        }

        return m_status;
    }

private:
    optional<struct stat> m_status;
};

PathInfo PathInfo::of_open(std::filesystem::path file, int descriptor) {
    struct stat status{};

    if (0 != ::fstat(descriptor, &status)) {
        throw system_error(errno, generic_category(), "Cannot look at " + file.string());
    }

    PathInfo info(std::move(file));

    info.m_data = make_unique<Data>(status);
    return info;
}

PathInfo::PathInfo(std::filesystem::path file)
    : m_path(std::move(file)) {}

PathInfo::~PathInfo() = default;

PathInfo::PathInfo(const PathInfo& other)
    : m_path(other.m_path)
    , m_data(other.m_data ? make_unique<Data>(*other.m_data) : nullptr) {}

PathInfo& PathInfo::operator=(const PathInfo& other) {
    if (this != &other) {
        *this = PathInfo(other);
    }

    return *this;
}

PathInfo::PathInfo(PathInfo&& other) noexcept = default;

PathInfo& PathInfo::operator=(PathInfo&& other) noexcept = default;

const std::filesystem::path& PathInfo::path() const noexcept {
    return m_path;
}

bool PathInfo::same_as(const PathInfo& other) const {
    const auto& status = _data().status(m_path);
    const auto& other_status = other._data().status(other.m_path);

    // A device, and an inode on it, are which file a file is, whatever its
    // name.
    return status && other_status && status->st_dev == other_status->st_dev
           && status->st_ino == other_status->st_ino;
}

optional<PathInfo::Details> PathInfo::details() const {
    const auto& status = _data().status(m_path);

    if (!status) {
        return nullopt;
    }

    Details details;

    details.kind = kind_of(*status);
    details.size = static_cast<uint64_t>(status->st_size);
    details.modified = to_microseconds(modified_of(*status));
    details.created = created_of(*status);
    details.writable = 0 != (status->st_mode & S_IWUSR);
    details.executable = 0 != (status->st_mode & S_IXUSR);
    return details;
}

PathInfo::Data& PathInfo::_data() const {
    if (!m_data) {
        m_data = make_unique<Data>();
    }

    return *m_data;
}

} // namespace io
