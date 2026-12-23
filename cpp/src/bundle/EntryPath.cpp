#include "EntryPath.hpp"

#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

using std::invalid_argument;
using std::string;
using std::string_view;

namespace {

constexpr char separator = '/';

// Throws invalid_argument, naming path, for a segment of it that no entry's
// path may have.
void check_segment(string_view segment, const string& path) {
    if (segment.empty()) {
        throw invalid_argument("An entry path must not be empty, start or end with \"/\", "
                               "or repeat one: "
                               + path);
    }

    if ("." == segment || ".." == segment) {
        throw invalid_argument("An entry path must not have a \"" + string(segment)
                               + "\" segment: " + path);
    }
}

// Throws invalid_argument for a path that no entry may have.
void check_path(const string& path) {
    // No file system can hold a name with one.
    if (path.find('\0') != string::npos) {
        throw invalid_argument("An entry path must not have a NUL: " + path);
    }

    string_view rest(path);
    auto segment_end = rest.find(separator);

    while (segment_end != string_view::npos) {
        check_segment(rest.substr(0, segment_end), path);
        rest.remove_prefix(segment_end + 1);
        segment_end = rest.find(separator);
    }

    check_segment(rest, path);
}

} // namespace

namespace bundle {

EntryPath EntryPath::parse(string_view text) {
    return EntryPath(string(text));
}

const string& EntryPath::to_string() const noexcept {
    return m_path;
}

EntryPath::EntryPath(string path)
    : m_path(std::move(path)) {
    check_path(m_path);
}

bool operator==(const EntryPath& left, const EntryPath& right) noexcept {
    return left.m_path == right.m_path;
}

bool operator!=(const EntryPath& left, const EntryPath& right) noexcept {
    return !(left == right);
}

bool operator<(const EntryPath& left, const EntryPath& right) noexcept {
    return left.m_path < right.m_path;
}

} // namespace bundle
