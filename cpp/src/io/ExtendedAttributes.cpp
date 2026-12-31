#include "ExtendedAttributes.hpp"

#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <system_error>
#include <vector>

#include <sys/types.h>
#include <sys/xattr.h>

using io::ExtendedAttributes;
using std::byte;
using std::errc;
using std::error_code;
using std::generic_category;
using std::make_error_code;
using std::min;
using std::nullopt;
using std::optional;
using std::size_t;
using std::sort;
using std::string;
using std::system_error;
using std::vector;
using std::filesystem::path;

namespace {

#if __APPLE__
// The errno for an attribute that is not there.
constexpr int no_attribute = ENOATTR;

ssize_t list_names(const path& path, char* data, size_t size) {
    return ::listxattr(path.c_str(), data, size, XATTR_NOFOLLOW);
}

ssize_t get_value(const path& path, const string& name, byte* data, size_t size) {
    return ::getxattr(path.c_str(), name.c_str(), data, size, 0, XATTR_NOFOLLOW);
}

int set_value(int descriptor, const string& name, const ExtendedAttributes::Data& value) {
    return ::fsetxattr(descriptor, name.c_str(), value.data(), value.size(), 0, 0);
}
#else
// The errno for an attribute that is not there.
constexpr int no_attribute = ENODATA;

ssize_t list_names(const path& path, char* data, size_t size) {
    return ::llistxattr(path.c_str(), data, size);
}

ssize_t get_value(const path& path, const string& name, byte* data, size_t size) {
    return ::lgetxattr(path.c_str(), name.c_str(), data, size);
}

int set_value(int descriptor, const string& name, const ExtendedAttributes::Data& value) {
    return ::fsetxattr(descriptor, name.c_str(), value.data(), value.size(), 0);
}
#endif // __APPLE__

// Whether error is what a filesystem that keeps no attributes gives.
bool is_unsupported(const error_code& error) {
    return errc::not_supported == error || errc::operation_not_supported == error;
}

// Throws std::system_error for a name that holds a NUL, which the platform
// would take to end there, and so to be another attribute's.
void check_name(const string& name) {
    if (string::npos != name.find('\0')) {
        throw system_error(make_error_code(errc::invalid_argument),
                           "The name of an extended attribute holds a NUL");
    }
}

// Fills buffer with all that read gives, and returns the error if it fails.
// Given where to put it and how much fits there, read gives its size, or -1
// with errno set. Given no room, it gives the size alone.
template<typename Buffer, typename Function>
error_code read_whole(Buffer& buffer, const Function& read) {
    while (true) {
        const auto expected = read(nullptr, 0);

        if (expected < 0) {
            return {errno, generic_category()};
        }

        // Room for one more than there is, since macOS gives as much of a
        // resource fork as fits, and does not say that there is more.
        buffer.resize(static_cast<size_t>(expected) + 1);

        const auto size = read(buffer.data(), buffer.size());

        if (size < 0 && ERANGE != errno) {
            return {errno, generic_category()};
        }

        // Otherwise it has grown since its size was read.
        if (size >= 0 && static_cast<size_t>(size) < buffer.size()) {
            buffer.resize(static_cast<size_t>(size));
            return {};
        }
    }
}

// The names in list, each of which ends with a NUL.
vector<string> split_names(const string& list) {
    vector<string> names;
    size_t start = 0;

    while (start < list.size()) {
        const auto end = min(list.find('\0', start), list.size());

        names.push_back(list.substr(start, end - start));
        start = end + 1;
    }

    return names;
}

} // namespace

namespace io {

vector<string> ExtendedAttributes::names(const path& path) {
    string list;
    const auto error = read_whole(
        list, [&path](char* data, size_t size) { return list_names(path, data, size); });

    if (is_unsupported(error)) {
        return {};
    }

    if (error) {
        throw system_error(error, "Cannot list the extended attributes of " + path.string());
    }

    auto names = split_names(list);

    sort(names.begin(), names.end());
    return names;
}

optional<ExtendedAttributes::Data> ExtendedAttributes::value(const path& path,
                                                             const string& name) {
    check_name(name);

    Data value;
    const auto error = read_whole(value, [&path, &name](byte* data, size_t size) {
        return get_value(path, name, data, size);
    });

    if (no_attribute == error.value() || is_unsupported(error)) {
        return nullopt;
    }

    if (error) {
        throw system_error(error,
                           "Cannot read the extended attribute " + name + " of " + path.string());
    }

    return value;
}

void ExtendedAttributes::set(int descriptor, const string& name, const Data& new_value) {
    check_name(name);

    if (0 != set_value(descriptor, name, new_value)) {
        const error_code error(errno, generic_category());

        throw system_error(error, "Cannot set the extended attribute " + name);
    }
}

} // namespace io
