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
#include "http/MediaTypes.hpp"
#include "types/Converter.hpp"
#include "types/Json.hpp"

using bundle::Bundle;
using bundle::EntryPath;
using http::MediaTypes;
using std::accumulate;
using std::back_inserter;
using std::invalid_argument;
using std::min;
using std::nullopt;
using std::numeric_limits;
using std::optional;
using std::size_t;
using std::string;
using std::string_view;
using std::to_string;
using std::transform;
using std::uint64_t;
using std::visit;
using types::Converter;
using types::Json;

namespace {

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

uint64_t size_of(const Json& value, const string& name) {
    if (!value.is_integer() || value.integer() < 0) {
        throw invalid_argument(name + " must be a non-negative integer");
    }

    return static_cast<uint64_t>(value.integer());
}

// path with its algorithm and hash in lower case (HttpApi §5.4). What follows
// them, a cipher and a key (BundleSpecification §7), is kept as it is.
string normalized(const string& path) {
    const auto algorithm_end = path.find('/');
    const auto hash_end = string::npos == algorithm_end ? string::npos
                                                        : path.find('/', algorithm_end + 1);
    const auto address_size = min(hash_end, path.size());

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
    const auto* size = metadata->find("size");

    if (nullptr != size) {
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

    const auto* const contents = value.find("contents");

    if (nullptr != contents && contents->is_object()) {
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

    const auto* const contents = value.find("contents");

    if (nullptr != contents && contents->is_object()) {
        return read_directory(value);
    }

    return visit(
        [](auto&& entry) -> Bundle::Contents { return std::forward<decltype(entry)>(entry); },
        read_entry(value));
}

// Throws invalid_argument unless there is a size for each of part_count parts,
// and they add up to file_size, where it is known.
void check_sizes(const Bundle::Sizes& sizes, size_t part_count,
                 const optional<uint64_t>& file_size) {
    if (sizes.size() != part_count) {
        throw invalid_argument("\"sizes\" must give one size for each of the "
                               + to_string(part_count) + " parts, not "
                               + to_string(sizes.size()));
    }

    uint64_t total = 0;

    for (const auto size : sizes) {
        if (size > numeric_limits<uint64_t>::max() - total) {
            throw invalid_argument("\"sizes\" add up to more than a file can hold");
        }

        total += size;
    }

    if (file_size && total != *file_size) {
        throw invalid_argument("\"sizes\" add up to " + to_string(total)
                               + ", not the file's size, " + to_string(*file_size));
    }
}

// Throws invalid_argument for a size over the most size_of() reads.
Json json_of(uint64_t size) {
    if (size > static_cast<uint64_t>(numeric_limits<int64_t>::max())) {
        throw invalid_argument("A size is too large to record: " + to_string(size));
    }

    return static_cast<int64_t>(size);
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

    if (m_metadata.content_type && !MediaTypes::is_media_type(*m_metadata.content_type)) {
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

optional<uint64_t> Bundle::File::size() const noexcept {
    if (m_sizes) {
        return accumulate(m_sizes->begin(), m_sizes->end(), uint64_t{0});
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
        Json::Array part_sizes;

        transform(m_sizes->begin(), m_sizes->end(), back_inserter(part_sizes), &json_of);
        object.emplace("sizes", std::move(part_sizes));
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
    // JSON is in UTF-8. A password-protected bundle is not JSON.
    const auto json = Converter::is_utf8(data) ? Json::try_parse(data) : nullopt;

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
