#include "Bundle.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <limits>
#include <numeric>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

#include "EntryPath.hpp"
#include "types/Converter.hpp"
#include "types/Json.hpp"

using bundle::Bundle;
using bundle::EntryPath;
using std::invalid_argument;
using std::nullopt;
using std::optional;
using std::string;
using std::string_view;
using types::Converter;
using types::Json;

namespace {

// MARK: Media types

// RFC 9110 §5.6.2.
constexpr string_view token_characters = "!#$%&'*+-.^_`|~0123456789"
                                         "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";

// Moves text past expected, if it starts with it.
bool skip(string_view& text, char expected) {
    if (text.empty() || text.front() != expected) {
        return false;
    }

    text.remove_prefix(1);
    return true;
}

// Moves text past the characters it starts with that are among characters.
// Whether there were any comes back.
bool skip_all(string_view& text, string_view characters) {
    const auto count = std::min(text.find_first_not_of(characters), text.size());

    text.remove_prefix(count);
    return count > 0;
}

// Moves text past the quoted string it starts with (RFC 9110 §5.6.4), of
// printable ASCII only. Whether it starts with one comes back.
bool skip_quoted_string(string_view& text) {
    if (!skip(text, '"')) {
        return false;
    }

    while (!skip(text, '"')) {
        // What follows a backslash is taken as it is, even a quote.
        (void)skip(text, '\\');

        if (text.empty() || text.front() < ' ' || text.front() > '~') {
            return false;
        }

        text.remove_prefix(1);
    }

    return true;
}

// Moves text past the parameter it starts with, "name=value". Whether it
// starts with one comes back.
bool skip_parameter(string_view& text) {
    return skip_all(text, token_characters) && skip(text, '=')
           && (skip_all(text, token_characters) || skip_quoted_string(text));
}

// Whether text is a media type (RFC 9110 §8.3.1). It is sent in a header, so
// it may have no control character, nor any beyond ASCII.
bool is_media_type(string_view text) {
    if (!skip_all(text, token_characters) || !skip(text, '/')
        || !skip_all(text, token_characters)) {
        return false;
    }

    while (!text.empty()) {
        (void)skip_all(text, " ");

        if (!skip(text, ';')) {
            return false;
        }

        (void)skip_all(text, " ");

        // RFC 9110 §5.6.6 lets a parameter be left out after its ";".
        const auto left_out = text.empty() || ';' == text.front();

        if (!left_out && !skip_parameter(text)) {
            return false;
        }
    }

    return true;
}

// MARK: Password protection

// Whether data ends as a password-protected bundle does: in a NUL and a
// descriptor (BundleSpecification §6.1), which a NUL and the bytes that place
// a drop may follow (§6.4). Only how a descriptor starts is looked at, so that
// one naming a scheme the node does not know is told apart too.
bool is_password_protected(string_view data) {
    constexpr string_view descriptor_start("\0PW-", 4);
    const auto last = data.rfind('\0');

    if (string_view::npos == last) {
        return false;
    }

    if (0 == data.compare(last, descriptor_start.size(), descriptor_start)) {
        return true;
    }

    const auto before = data.substr(0, last).rfind('\0');

    return before != string_view::npos
           && 0 == data.compare(before, descriptor_start.size(), descriptor_start);
}

// MARK: Fields

optional<string> optional_text(const Json& object, const string& key) {
    const auto* value = object.find(key);

    if (nullptr == value) {
        return nullopt;
    }

    if (!value->is_string()) {
        throw invalid_argument("\"" + key + "\" must be a string");
    }

    return value->string();
}

std::uint64_t size_of(const Json& value, const string& name) {
    if (!value.is_integer() || value.integer() < 0) {
        throw invalid_argument(name + " must be a non-negative integer");
    }

    return static_cast<std::uint64_t>(value.integer());
}

// path with its algorithm and hash in lower case (HttpApi §5.4). What follows
// them, a cipher and a key (BundleSpecification §7), is kept as it is.
string normalized(const string& path) {
    const auto algorithm_end = path.find('/');
    const auto hash_end = string::npos == algorithm_end ? string::npos
                                                        : path.find('/', algorithm_end + 1);
    const auto address_size = std::min(hash_end, path.size());

    return Converter::lower_case(string_view(path).substr(0, address_size))
           + path.substr(address_size);
}

Bundle::CasPaths cas_paths(const Json& value, const string& name) {
    if (!value.is_array()) {
        throw invalid_argument(name + " must be an array of strings");
    }

    Bundle::CasPaths paths;
    paths.reserve(value.size());

    for (const auto& path : value.array()) {
        if (!path.is_string()) {
            throw invalid_argument(name + " must be an array of strings");
        }

        paths.push_back(normalized(path.string()));
    }

    return paths;
}

Bundle::CasPaths optional_cas_paths(const Json& object, const string& key) {
    const auto* value = object.find(key);

    return nullptr == value ? Bundle::CasPaths() : cas_paths(*value, "\"" + key + "\"");
}

optional<Bundle::Sizes> part_sizes(const Json& object) {
    const auto* value = object.find("sizes");

    if (nullptr == value) {
        return nullopt;
    }

    if (!value->is_array()) {
        throw invalid_argument("\"sizes\" must be an array of integers");
    }

    Bundle::Sizes sizes;
    sizes.reserve(value->size());

    for (const auto& size : value->array()) {
        sizes.push_back(size_of(size, "Each of \"sizes\""));
    }

    return sizes;
}

optional<Bundle::WholeHash> whole_hash(const Json& metadata) {
    const auto algorithm = optional_text(metadata, "algorithm");
    const auto hash = optional_text(metadata, "hash");

    if (algorithm.has_value() != hash.has_value()) {
        throw invalid_argument(R"("algorithm" and "hash" must be given together)");
    }

    if (!algorithm || !hash) {
        return nullopt;
    }

    return Bundle::WholeHash{Converter::lower_case(*algorithm), Converter::lower_case(*hash)};
}

// Only what is used of a file's metadata is read. The rest, its extended
// attributes among it, is passed over, whatever it holds.
Bundle::Metadata file_metadata(const Json& object) {
    const auto* metadata = object.find("metadata");

    if (nullptr == metadata) {
        return {};
    }

    if (!metadata->is_object()) {
        throw invalid_argument("\"metadata\" must be an object");
    }

    Bundle::Metadata recorded;

    if (const auto* size = metadata->find("size"); nullptr != size) {
        recorded.size = size_of(*size, "\"size\"");
    }

    recorded.whole_hash = whole_hash(*metadata);
    recorded.content_type = optional_text(*metadata, "content_type");
    return recorded;
}

// MARK: Shapes

// The file, symlink, or marker object describes.
Bundle::Entry read_entry(const Json& object) {
    const auto* contents = object.find("contents");

    if (nullptr == contents) {
        return Bundle::DirectoryMarker{};
    }

    if (contents->is_array()) {
        return Bundle::File(cas_paths(*contents, "\"contents\""), part_sizes(object),
                            file_metadata(object));
    }

    if (contents->is_string()) {
        return Bundle::Symlink(contents->string());
    }

    throw invalid_argument("\"contents\" must be an array, an object, or a string");
}

// What a directory holds at a path: none for null, which hides it.
optional<Bundle::Entry> read_directory_entry(const Json& value) {
    if (value.is_null()) {
        return nullopt;
    }

    if (!value.is_object()) {
        throw invalid_argument("A directory entry must be a JSON object or null");
    }

    if (value.has("signature")) {
        throw invalid_argument("A directory entry cannot be a signed bundle");
    }

    if (value.has("contents") && value.at("contents").is_object()) {
        throw invalid_argument("A directory entry cannot itself be a directory bundle");
    }

    return read_entry(value);
}

Bundle::Directory read_directory(const Json& object) {
    Bundle::Directory directory;

    for (const auto& [path, value] : object.at("contents").object()) {
        auto entry_path = EntryPath::parse(path);

        try {
            directory.entries.emplace(std::move(entry_path), read_directory_entry(value));
        } catch (const invalid_argument& error) {
            throw invalid_argument("Entry \"" + path + "\": " + error.what());
        }
    }

    directory.versions = optional_cas_paths(object, "versions");
    directory.extensions = optional_cas_paths(object, "extensions");
    return directory;
}

Bundle::Contents read_contents(const Json& value) {
    if (!value.is_object()) {
        throw invalid_argument("A bundle must be a JSON object");
    }

    if (value.has("signature")) {
        return Bundle::Signed{};
    }

    if (value.has("contents") && value.at("contents").is_object()) {
        return read_directory(value);
    }

    return std::visit(
        [](auto&& entry) -> Bundle::Contents { return std::forward<decltype(entry)>(entry); },
        read_entry(value));
}

// The JSON data is, or none if it is not JSON in UTF-8.
optional<Json> json_in(string_view data) {
    if (!Converter::is_utf8(data)) {
        return nullopt;
    }

    try {
        return Json::parse(data);
    } catch (const invalid_argument&) {
        // Not JSON, as a password-protected bundle is not: none.
        return nullopt;
    }
}

// Throws invalid_argument unless there is a size for each of part_count parts,
// and they add up to file_size, where it is known.
void check_sizes(const Bundle::Sizes& sizes, std::size_t part_count,
                 const optional<std::uint64_t>& file_size) {
    if (sizes.size() != part_count) {
        throw invalid_argument("\"sizes\" must give one size for each of the "
                               + std::to_string(part_count) + " parts, not "
                               + std::to_string(sizes.size()));
    }

    std::uint64_t total = 0;

    for (const auto size : sizes) {
        if (size > std::numeric_limits<std::uint64_t>::max() - total) {
            throw invalid_argument("\"sizes\" add up to more than a file can hold");
        }

        total += size;
    }

    if (file_size && total != *file_size) {
        throw invalid_argument("\"sizes\" add up to " + std::to_string(total)
                               + ", not the file's size, " + std::to_string(*file_size));
    }
}

// Throws out_of_range for a size JSON cannot hold.
Json json_of(std::uint64_t size) {
    constexpr auto most_size = static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());

    if (size > most_size) {
        throw std::out_of_range("A size is more than JSON can hold: " + std::to_string(size));
    }

    return static_cast<std::int64_t>(size);
}

} // namespace

namespace bundle {

// MARK: File

Bundle::File::File(CasPaths parts, optional<Sizes> sizes, Metadata metadata)
    : m_parts(std::move(parts))
    , m_sizes(std::move(sizes))
    , m_metadata(std::move(metadata)) {
    if (m_sizes) {
        check_sizes(*m_sizes, m_parts.size(), m_metadata.size);
    }

    if (m_metadata.content_type && !is_media_type(*m_metadata.content_type)) {
        throw invalid_argument("\"content_type\" must be a media type: "
                               + *m_metadata.content_type);
    }
}

const Bundle::CasPaths& Bundle::File::parts() const noexcept {
    return m_parts;
}

const optional<Bundle::Sizes>& Bundle::File::sizes() const noexcept {
    return m_sizes;
}

const Bundle::Metadata& Bundle::File::metadata() const noexcept {
    return m_metadata;
}

optional<std::uint64_t> Bundle::File::size() const noexcept {
    if (m_sizes) {
        return std::accumulate(m_sizes->begin(), m_sizes->end(), std::uint64_t{0});
    }

    return m_metadata.size;
}

Json Bundle::File::to_json() const {
    Json::Object recorded;
    Json::Object object;

    if (m_metadata.size) {
        recorded.emplace("size", json_of(*m_metadata.size));
    }

    if (m_metadata.whole_hash) {
        recorded.emplace("algorithm", m_metadata.whole_hash->algorithm);
        recorded.emplace("hash", m_metadata.whole_hash->hash);
    }

    if (m_metadata.content_type) {
        recorded.emplace("content_type", *m_metadata.content_type);
    }

    object.emplace("contents", Json::Array(m_parts.begin(), m_parts.end()));
    object.emplace("metadata", std::move(recorded));

    if (m_sizes) {
        Json::Array listed;

        std::transform(m_sizes->begin(), m_sizes->end(), std::back_inserter(listed),
                       [](std::uint64_t size) { return json_of(size); });
        object.emplace("sizes", std::move(listed));
    }

    return object;
}

// MARK: Symlink

Bundle::Symlink::Symlink(string target)
    : m_target(std::move(target)) {
    if (m_target.empty() || '/' == m_target.front() || m_target.find('\0') != string::npos) {
        throw invalid_argument("A symlink's target must be a relative path, with no NUL: "
                               + m_target);
    }
}

const string& Bundle::Symlink::target() const noexcept {
    return m_target;
}

// MARK: Bundle

Bundle Bundle::parse(string_view data) {
    const auto json = json_in(data);

    if (json) {
        return Bundle(read_contents(*json));
    }

    if (is_password_protected(data)) {
        return Bundle(PasswordProtected{});
    }

    throw invalid_argument("A bundle must be JSON or password-protected");
}

Bundle::Bundle(Contents contents)
    : m_contents(std::move(contents)) {}

const Bundle::Contents& Bundle::contents() const noexcept {
    return m_contents;
}

} // namespace bundle
