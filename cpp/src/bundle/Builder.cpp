#include "Builder.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "Bundle.hpp"
#include "EntryPath.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"
#include "storage/Zlib.hpp"
#include "types/Check.hpp"
#include "types/Converter.hpp"
#include "types/Json.hpp"

using bundle::Builder;
using bundle::Bundle;
using bundle::EntryPath;
using std::back_inserter;
using std::int64_t;
using std::invalid_argument;
using std::logic_error;
using std::map;
using std::min;
using std::next;
using std::nullopt;
using std::optional;
using std::size_t;
using std::string;
using std::string_view;
using std::to_string;
using std::transform;
using std::uint64_t;
using storage::IDataSource;
using storage::Identifier;
using storage::Zlib;
using types::Check;
using types::Converter;
using types::Json;

namespace {

using Data = Builder::Data;

// MARK: Paths

// Whether path, or a directory it is in, is hidden, as the .DS_Store files
// Finder leaves are.
bool is_hidden(string_view path) {
    return (!path.empty() && '.' == path.front()) || path.find("/.") != string_view::npos;
}

// Why the file at path is skipped, or nothing if it is not.
optional<string> reason_to_skip(const string& path) {
    if (!Converter::is_utf8(path)) {
        return "Path is not UTF-8";
    }

    try {
        (void)EntryPath::parse(path);
    } catch (const invalid_argument& error) {
        // Not a path a bundle can hold: why.
        return error.what();
    }

    if (is_hidden(path)) {
        return "Hidden";
    }

    return nullopt;
}

// MARK: Storing

// Stores content, compressed unless that is no smaller, if store lacks it.
// Throws logic_error if it is over max_object_bytes even so.
Identifier store_object(const Data& content, const IDataSource& store, size_t max_object_bytes) {
    auto identifier = Identifier::of(content);

    if (store.has(identifier)) {
        return identifier;
    }

    const auto compressed = Zlib::compress(content, Zlib::max_level);
    const auto& body = compressed.size() < content.size() ? compressed : content;

    if (body.size() > max_object_bytes) {
        throw logic_error(to_string(content.size()) + " bytes do not fit in "
                          + to_string(max_object_bytes) + ", even compressed");
    }

    store.put(identifier, body);
    return identifier;
}

// The file content is, each of its parts stored. An empty one has no parts.
Bundle::File store_file(const Data& content, const IDataSource& store, size_t max_object_bytes) {
    Bundle::CasPaths parts;
    Bundle::Sizes sizes;

    for (size_t offset = 0; offset < content.size(); offset += max_object_bytes) {
        const auto size = min(content.size() - offset, max_object_bytes);
        const auto begin = next(content.begin(), static_cast<Data::difference_type>(offset));
        const auto end = next(begin, static_cast<Data::difference_type>(size));

        parts.push_back(store_object(Data(begin, end), store, max_object_bytes).to_string());
        sizes.push_back(size);
    }

    const auto whole = Identifier::of(content);
    Bundle::Metadata metadata;

    metadata.size = content.size();
    metadata.whole_hash = Bundle::WholeHash{whole.algorithm(), whole.hash()};
    return {std::move(parts), std::move(sizes), std::move(metadata)};
}

// MARK: JSON

Json json_of(uint64_t size) {
    return static_cast<int64_t>(size);
}

// Only what store_file() records is written.
Json json_of(const Bundle::File& file) {
    const auto& recorded = file.metadata();
    Json::Object metadata;
    Json::Object object;

    if (recorded.size) {
        metadata.emplace("size", json_of(*recorded.size));
    }

    if (recorded.whole_hash) {
        metadata.emplace("algorithm", recorded.whole_hash->algorithm);
        metadata.emplace("hash", recorded.whole_hash->hash);
    }

    object.emplace("contents", Json::Array(file.parts().begin(), file.parts().end()));
    object.emplace("metadata", std::move(metadata));

    if (file.sizes()) {
        Json::Array sizes;

        transform(file.sizes()->begin(), file.sizes()->end(), back_inserter(sizes),
                  [](uint64_t size) { return json_of(size); });
        object.emplace("sizes", std::move(sizes));
    }

    return object;
}

Json json_of(const map<EntryPath, Bundle::File>& files) {
    Json::Object contents;
    Json::Object directory;

    for (const auto& [path, file] : files) {
        contents.emplace(path.to_string(), json_of(file));
    }

    directory.emplace("contents", std::move(contents));
    return directory;
}

} // namespace

namespace bundle {

Builder::Builder(IDataSource::Ptr store, size_t max_object_bytes)
    : m_store(Check::present(std::move(store), "A bundle builder's store"))
    , m_max_object_bytes(Check::positive(max_object_bytes, "storage.max_object_bytes")) {}

void Builder::add(const string& path, const Data& content) {
    const auto reason = reason_to_skip(path);

    if (reason) {
        m_skipped_files.insert_or_assign(path, *reason);
        return;
    }

    m_files.insert_or_assign(EntryPath::parse(path),
                             store_file(content, *m_store, m_max_object_bytes));
}

const Builder::ReasonsByPath& Builder::skipped_files() const noexcept {
    return m_skipped_files;
}

Identifier Builder::store_bundle() const {
    const auto text = json_of(m_files).dump_ascii();

    return store_object(Converter::bytes_of(text), *m_store, m_max_object_bytes);
}

} // namespace bundle
