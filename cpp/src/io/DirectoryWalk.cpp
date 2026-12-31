#include "DirectoryWalk.hpp"

#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include "IReader.hpp"
#include "IgnoredPaths.hpp"
#include "PathInfo.hpp"

using io::DirectoryWalk;
using io::IReader;
using std::byte;
using std::errc;
using std::generic_category;
using std::greater;
using std::make_error_code;
using std::make_unique;
using std::nullopt;
using std::optional;
using std::size_t;
using std::sort;
using std::string;
using std::system_error;
using std::unique_ptr;
using std::vector;
using std::filesystem::path;
using std::filesystem::read_symlink;

namespace {

// How each is opened. Only the folder walked may be given through a symlink:
// elsewhere, one has taken the place of what was listed. A FIFO is not waited
// on.
constexpr int folder_walked = O_RDONLY | O_CLOEXEC | O_DIRECTORY;
constexpr int folder_beneath = O_RDONLY | O_CLOEXEC | O_DIRECTORY | O_NOFOLLOW;
constexpr int file_beneath = O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK;

// Throws std::system_error for what errno says went wrong with file.
[[noreturn]] void fail(const string& what, const path& file) {
    throw system_error(errno, generic_category(), what + " " + file.string());
}

// A file descriptor, closed when this is destroyed.
class Descriptor {
public:
    // Throws std::system_error when file cannot be opened.
    Descriptor(const path& file, int flags)
        // open() takes the mode of a file it makes as C's variable arguments.
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg)
        : m_value(::open(file.c_str(), flags)) {
        if (m_value < 0) {
            fail("Cannot open", file);
        }
    }

    ~Descriptor() {
        if (m_value >= 0) {
            (void)::close(m_value);
        }
    }

    [[nodiscard]] int value() const noexcept {
        return m_value;
    }

    // Leaves it to the caller to close.
    void release() noexcept {
        m_value = -1;
    }

    Descriptor(const Descriptor&) = delete;
    Descriptor& operator=(const Descriptor&) = delete;
    Descriptor(Descriptor&&) = delete;
    Descriptor& operator=(Descriptor&&) = delete;

private:
    int m_value;
};

// Reads a regular file, and nothing else that may be where it was.
class RegularFileReader final : public IReader {
public:
    // Throws std::system_error when file is not one, or cannot be opened.
    explicit RegularFileReader(path file)
        : m_file(std::move(file))
        , m_descriptor(m_file, file_beneath) {
        struct stat status{};

        if (0 != ::fstat(m_descriptor.value(), &status)) {
            fail("Cannot look at", m_file);
        }

        if (!S_ISREG(status.st_mode)) {
            throw system_error(make_error_code(errc::invalid_argument),
                               "Not a regular file: " + m_file.string());
        }
    }

    [[nodiscard]] optional<size_t> read_some(byte* data, size_t size) override {
        if (0 == size) {
            return size_t{0};
        }

        auto count = ::read(m_descriptor.value(), data, size);

        while (count < 0 && EINTR == errno) {
            count = ::read(m_descriptor.value(), data, size);
        }

        if (count < 0) {
            fail("Cannot read", m_file);
        }

        if (0 == count) {
            return nullopt;
        }

        return static_cast<size_t>(count);
    }

private:
    path m_file;
    Descriptor m_descriptor;
};

struct DirectoryCloser {
    void operator()(DIR* directory) const noexcept {
        (void)::closedir(directory);
    }
};

using OpenDirectory = unique_ptr<DIR, DirectoryCloser>;

// Throws std::system_error when folder cannot be opened with flags, or is not
// a directory.
OpenDirectory open_directory(const path& folder, int flags) {
    Descriptor descriptor(folder, flags);
    OpenDirectory directory(::fdopendir(descriptor.value()));

    if (!directory) {
        fail("Cannot list", folder);
    }

    descriptor.release();
    return directory;
}

// The names in folder, last first, opened with flags. Throws std::system_error
// when it cannot be listed. std::filesystem's own listing would follow a
// symlink that has taken the folder's place.
vector<string> names_in(const path& folder, int flags) {
    const auto directory = open_directory(folder, flags);
    vector<string> names;

    while (true) {
        // Only an error sets it: the end of the directory does not.
        errno = 0;

        // No other thread has this directory open.
        // NOLINTNEXTLINE(concurrency-mt-unsafe)
        const auto* const entry = ::readdir(directory.get());

        if (nullptr == entry) {
            break;
        }

        string name(static_cast<const char*>(entry->d_name));

        if ("." != name && ".." != name) {
            names.push_back(std::move(name));
        }
    }

    if (0 != errno) {
        fail("Cannot list", folder);
    }

    sort(names.begin(), names.end(), greater<>());
    return names;
}

} // namespace

namespace io {

IReader::Ptr DirectoryWalk::open(const PathInfo& file) {
    return make_unique<RegularFileReader>(file.path());
}

DirectoryWalk::DirectoryWalk(const path& folder, IgnoredPaths ignored)
    : m_ignored(std::move(ignored)) {
    m_ignored.check(folder);
    m_listings.push_back({folder, "", names_in(folder, folder_walked)});
}

optional<DirectoryWalk::Item> DirectoryWalk::next() {
    while (!m_listings.empty()) {
        auto& listing = m_listings.back();

        if (listing.names.empty()) {
            m_listings.pop_back();
            continue;
        }

        const auto name = std::move(listing.names.back());
        Item item{listing.prefix + name, PathInfo(listing.folder / name), "", nullopt};

        listing.names.pop_back();

        try {
            if (m_ignored.includes(item.info)) {
                continue;
            }

            _look_at(item);
        } catch (const system_error& error) {
            item.problem = error.what();
        }

        return item;
    }

    return nullopt;
}

// Throws std::system_error when it cannot be looked at, or listed.
void DirectoryWalk::_look_at(Item& item) {
    const auto& file = item.info.path();
    const auto details = item.info.details();

    if (!details) {
        throw system_error(make_error_code(errc::no_such_file_or_directory),
                           "Cannot look at " + file.string());
    }

    if (PathInfo::Kind::Symlink == details->kind) {
        item.target = read_symlink(file).string();
    }

    if (PathInfo::Kind::Directory == details->kind) {
        m_listings.push_back({file, item.path + "/", names_in(file, folder_beneath)});
    }
}

} // namespace io
