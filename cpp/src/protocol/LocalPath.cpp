#include "LocalPath.hpp"

#include <cstddef>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "crypto/IHasher.hpp"
#include "types/Constants.hpp"
#include "types/Converter.hpp"

using crypto::IHasher;
using std::invalid_argument;
using std::nullopt;
using std::optional;
using std::size_t;
using std::string;
using std::string_view;
using std::vector;
using types::Converter;
using types::hex_digits_either_case;

namespace {

constexpr char separator = '/';
constexpr string_view nul("\0", 1);
constexpr size_t request_id_size = 16;

// text without what is redundant in it. Throws invalid_argument for text that
// is not a path a request may name.
string normalized(string_view text) {
    if (text.empty() || separator != text.front()) {
        throw invalid_argument("A local path must be absolute: " + string(text));
    }

    // No file system can hold a name with one.
    if (text.find('\0') != string_view::npos) {
        throw invalid_argument("A local path must not have a NUL: " + string(text));
    }

    string path;
    auto rest = text;

    while (!rest.empty()) {
        // Past the separator that rest starts with.
        rest.remove_prefix(1);

        const auto segment = rest.substr(0, rest.find(separator));

        if (".." == segment) {
            throw invalid_argument("A local path must not have a \"..\" segment: " + string(text));
        }

        if (!segment.empty() && "." != segment) {
            path += separator;
            path += segment;
        }

        rest.remove_prefix(segment.size());
    }

    return path.empty() ? string(1, separator) : path;
}

} // namespace

namespace protocol {

LocalPath LocalPath::parse(string_view text) {
    return LocalPath(normalized(text));
}

string LocalPath::request_id(const vector<string_view>& parts) {
    const auto hasher = IHasher::Sha256();
    string_view between;

    // A NUL is in no part, so no two lists of parts are joined alike.
    for (const auto part : parts) {
        hasher->update(between);
        hasher->update(part);
        between = nul;
    }

    return hasher->hex_digest().substr(0, request_id_size);
}

optional<string> LocalPath::try_parse_request_id(string_view text) {
    if (request_id_size != text.size()
        || string_view::npos != text.find_first_not_of(hex_digits_either_case)) {
        return nullopt;
    }

    return Converter::lower_case(text);
}

const string& LocalPath::to_string() const noexcept {
    return m_path;
}

LocalPath::LocalPath(string path)
    : m_path(std::move(path)) {}

} // namespace protocol
