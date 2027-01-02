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
#include "crypto/Base64.hpp"
#include "http/MediaTypes.hpp"
#include "logger/Logger.hpp"
#include "types/Converter.hpp"
#include "types/Json.hpp"

using bundle::Bundle;
using bundle::EntryPath;
using crypto::Base64;
using http::MediaTypes;
using std::accumulate;
using std::back_inserter;
using std::domain_error;
using std::get;
using std::get_if;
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

// MARK: Properties

// The text at key, or nothing for what is not text.
optional<string> readable_text(const Json& object, const string& key) {
    const auto* const value = object.find(key);

    return nullptr != value && value->is_string() ? optional(value->string()) : nullopt;
}

bool is_true(const Json& object, const string& key) {
    const auto* const value = object.find(key);

    return nullptr != value && value->is_boolean() && value->boolean();
}

Bundle::ExtendedAttributes readable_xattrs(const Json& metadata) {
    Bundle::ExtendedAttributes xattrs;
    const auto* const recorded = metadata.find("xattrs");

    if (nullptr == recorded || !recorded->is_object()) {
        return xattrs;
    }

    for (const auto& [name, value] : recorded->object()) {
        try {
            if (value.is_string()) {
                xattrs.set(name, value.string());
            } else {
                xattrs.set(name, cas_paths(value, "An extended attribute"));
            }
        } catch (const invalid_argument& error) {
            // Not an attribute that can be read: passed over, as serving a
            // file does not use it.
            lDebug << "Passing over the extended attribute" << name + ":" << error.what();
            continue;
        }
    }

    return xattrs;
}

// What can be read of the properties object's metadata records.
Bundle::Properties readable_properties(const Json& object) {
    const auto* const metadata = object.find("metadata");

    if (nullptr == metadata) {
        return {};
    }

    return {
        readable_text(*metadata, "created"),
        readable_text(*metadata, "modified"),
        is_true(*metadata, "writable"),
        is_true(*metadata, "executable"),
        readable_xattrs(*metadata),
    };
}

// None if any of them cannot be read.
Bundle::FileVersions readable_versions(const Json& object) {
    const auto* const value = object.find("versions");

    if (nullptr == value || !value->is_array()) {
        return {};
    }

    Bundle::FileVersions versions;

    try {
        for (const auto& version : value->array()) {
            versions.push_back(cas_paths(version, "Each of \"versions\""));
        }
    } catch (const invalid_argument& error) {
        // Not a file's versions: passed over, as serving a file does not use
        // them.
        lDebug << "Passing over a file's versions:" << error.what();
        return {};
    }

    return versions;
}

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
    recorded.properties = readable_properties(object);
    return recorded;
}

// MARK: Shapes

// The file, symlink, or marker object describes.
Bundle::Entry read_entry(const Json& object) {
    const auto* contents = object.find(Bundle::contents_member);

    if (nullptr == contents) {
        return Bundle::DirectoryMarker{readable_properties(object)};
    }

    if (contents->is_array()) {
        return Bundle::File(cas_paths(*contents, "\"contents\""), part_sizes(object),
                            file_metadata(object), readable_versions(object));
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

    if (value.has(Bundle::signature_member)) {
        throw invalid_argument("A directory entry cannot be a signed bundle");
    }

    const auto* const contents = value.find(Bundle::contents_member);

    if (nullptr != contents && contents->is_object()) {
        throw invalid_argument("A directory entry cannot itself be a directory bundle");
    }

    return read_entry(value);
}

Bundle::Directory read_directory(const Json& object) {
    Bundle::Directory directory;

    for (const auto& [path, value] : object.at(Bundle::contents_member).object()) {
        auto entry_path = EntryPath::parse(path);

        try {
            directory.entries.emplace(std::move(entry_path), read_directory_entry(value));
        } catch (const invalid_argument& error) {
            throw invalid_argument("Entry \"" + path + "\": " + error.what());
        }
    }

    directory.versions = optional_cas_paths(object, "versions");
    directory.extensions = optional_cas_paths(object, Bundle::extensions_member);
    directory.properties = readable_properties(object);
    return directory;
}

Bundle::Contents read_contents(const Json& value) {
    if (!value.is_object()) {
        throw invalid_argument("A bundle must be a JSON object");
    }

    if (value.has(Bundle::signature_member)) {
        return Bundle::Signed{};
    }

    const auto* const contents = value.find(Bundle::contents_member);

    if (nullptr != contents && contents->is_object()) {
        return read_directory(value);
    }

    return visit(
        [](auto&& entry) -> Bundle::Contents { return std::forward<decltype(entry)>(entry); },
        read_entry(value));
}

// Throws invalid_argument unless text is base64 with its padding, which
// decode() also takes within text.
void check_base64(const string& text) {
    const auto padding = text.find('=');

    if (padding != string::npos && text.find_first_not_of('=', padding) != string::npos) {
        throw invalid_argument("Base64 must have padding only at its end");
    }

    (void)Base64::decode(text);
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

// MARK: Writing

// Throws invalid_argument for a size over the most size_of() reads.
Json json_of(uint64_t size) {
    if (size > static_cast<uint64_t>(numeric_limits<int64_t>::max())) {
        throw invalid_argument("A size is too large to record: " + to_string(size));
    }

    return static_cast<int64_t>(size);
}

Json json_of(const Bundle::CasPaths& paths) {
    return Json::Array(paths.begin(), paths.end());
}

Json json_of(const Bundle::ExtendedAttributes& xattrs) {
    Json::Object object;

    for (const auto& [name, value] : xattrs.by_name()) {
        const auto* const text = get_if<string>(&value);

        object.emplace(name, nullptr != text ? Json(*text)
                                             : json_of(get<Bundle::CasPaths>(value)));
    }

    return object;
}

// The members of a "metadata" object that record properties.
Json::Object members_of(const Bundle::Properties& properties) {
    Json::Object members;

    if (properties.created) {
        members.emplace("created", *properties.created);
    }

    if (properties.modified) {
        members.emplace("modified", *properties.modified);
    }

    if (properties.writable) {
        members.emplace("writable", true);
    }

    if (properties.executable) {
        members.emplace("executable", true);
    }

    if (!properties.xattrs.by_name().empty()) {
        members.emplace("xattrs", json_of(properties.xattrs));
    }

    return members;
}

// Adds value to object at key, unless it is empty, its default.
template<typename Value>
void add_unless_empty(Json::Object& object, const string& key, Value value) {
    if (!value.empty()) {
        object.emplace(key, std::move(value));
    }
}

Json json_of(const Bundle::File& file) {
    return file.to_json();
}

Json json_of(const Bundle::Symlink& link) {
    return Json::Object{{Bundle::contents_member, link.target()}};
}

Json json_of(const Bundle::DirectoryMarker& marker) {
    Json::Object object;

    add_unless_empty(object, "metadata", members_of(marker.properties));
    return object;
}

// Null for none, which hides the path.
Json json_of(const optional<Bundle::Entry>& entry) {
    return entry ? visit([](const auto& kind) { return json_of(kind); }, *entry) : Json();
}

Json json_of(const Bundle::Directory& directory) {
    Json::Object contents;
    Json::Object object;

    for (const auto& [path, entry] : directory.entries) {
        contents.emplace(path.to_string(), json_of(entry));
    }

    object.emplace(Bundle::contents_member, std::move(contents));
    add_unless_empty(object, "metadata", members_of(directory.properties));
    add_unless_empty(object, "versions", json_of(directory.versions).array());
    add_unless_empty(object, Bundle::extensions_member, json_of(directory.extensions).array());
    return object;
}

Json json_of(const Bundle::Signed& /*unused*/) {
    throw domain_error("A signed bundle cannot be written");
}

Json json_of(const Bundle::PasswordProtected& /*unused*/) {
    throw domain_error("A password-protected bundle cannot be written");
}

} // namespace

namespace bundle {

// MARK: ExtendedAttributes

void Bundle::ExtendedAttributes::set(const string& name, Value value) {
    if (name.empty() || name.find('\0') != string::npos || !Converter::is_utf8(name)) {
        throw invalid_argument("An extended attribute's name must be UTF-8, and not empty, "
                               "with no NUL: "
                               + name);
    }

    const auto* const text = get_if<string>(&value);

    if (nullptr != text) {
        check_base64(*text);
    }

    m_by_name.insert_or_assign(name, std::move(value));
}

const Bundle::ExtendedAttributes::ByName& Bundle::ExtendedAttributes::by_name() const noexcept {
    return m_by_name;
}

// MARK: File

Bundle::File::File(CasPaths parts, optional<Sizes> sizes, Metadata metadata,
                   FileVersions versions)
    : m_parts(std::move(parts))
    , m_sizes(std::move(sizes))
    , m_metadata(std::move(metadata))
    , m_versions(std::move(versions)) {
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

const Bundle::FileVersions& Bundle::File::versions() const noexcept {
    return m_versions;
}

optional<uint64_t> Bundle::File::size() const noexcept {
    if (m_sizes) {
        return accumulate(m_sizes->begin(), m_sizes->end(), uint64_t{0});
    }

    return m_metadata.size;
}

Json Bundle::File::to_json() const {
    auto recorded = members_of(m_metadata.properties);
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

    object.emplace(Bundle::contents_member, json_of(m_parts));
    add_unless_empty(object, "metadata", std::move(recorded));

    if (m_sizes) {
        Json::Array part_sizes;

        transform(m_sizes->begin(), m_sizes->end(), back_inserter(part_sizes),
                  [](uint64_t size) { return json_of(size); });
        object.emplace("sizes", std::move(part_sizes));
    }

    Json::Array earlier_files;

    transform(m_versions.begin(), m_versions.end(), back_inserter(earlier_files),
              [](const CasPaths& version) { return json_of(version); });
    add_unless_empty(object, "versions", std::move(earlier_files));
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
        return from_json(*json);
    }

    if (is_password_protected(data)) {
        return Bundle(PasswordProtected{});
    }

    throw invalid_argument("A bundle must be JSON or password-protected");
}

Bundle Bundle::from_json(const Json& value) {
    return Bundle(read_contents(value));
}

Bundle::Bundle(Contents contents)
    : m_contents(std::move(contents)) {}

const Bundle::Contents& Bundle::contents() const noexcept {
    return m_contents;
}

Json Bundle::to_json() const {
    return visit([](const auto& kind) { return json_of(kind); }, m_contents);
}

// MARK: Comparison

bool operator==(const Bundle::WholeHash& left, const Bundle::WholeHash& right) {
    return left.algorithm == right.algorithm && left.hash == right.hash;
}

bool operator!=(const Bundle::WholeHash& left, const Bundle::WholeHash& right) {
    return !(left == right);
}

bool operator==(const Bundle::ExtendedAttributes& left, const Bundle::ExtendedAttributes& right) {
    return left.m_by_name == right.m_by_name;
}

bool operator!=(const Bundle::ExtendedAttributes& left, const Bundle::ExtendedAttributes& right) {
    return !(left == right);
}

bool operator==(const Bundle::Properties& left, const Bundle::Properties& right) {
    return left.created == right.created
           && left.modified == right.modified
           && left.writable == right.writable
           && left.executable == right.executable
           && left.xattrs == right.xattrs;
}

bool operator!=(const Bundle::Properties& left, const Bundle::Properties& right) {
    return !(left == right);
}

bool operator==(const Bundle::Metadata& left, const Bundle::Metadata& right) {
    return left.size == right.size
           && left.whole_hash == right.whole_hash
           && left.content_type == right.content_type
           && left.properties == right.properties;
}

bool operator!=(const Bundle::Metadata& left, const Bundle::Metadata& right) {
    return !(left == right);
}

bool operator==(const Bundle::File& left, const Bundle::File& right) {
    return left.m_parts == right.m_parts
           && left.m_sizes == right.m_sizes
           && left.m_metadata == right.m_metadata
           && left.m_versions == right.m_versions;
}

bool operator!=(const Bundle::File& left, const Bundle::File& right) {
    return !(left == right);
}

bool operator==(const Bundle::Symlink& left, const Bundle::Symlink& right) noexcept {
    return left.m_target == right.m_target;
}

bool operator!=(const Bundle::Symlink& left, const Bundle::Symlink& right) noexcept {
    return !(left == right);
}

bool operator==(const Bundle::DirectoryMarker& left, const Bundle::DirectoryMarker& right) {
    return left.properties == right.properties;
}

bool operator!=(const Bundle::DirectoryMarker& left, const Bundle::DirectoryMarker& right) {
    return !(left == right);
}

} // namespace bundle
