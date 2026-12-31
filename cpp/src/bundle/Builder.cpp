#include "Builder.hpp"

#include <cstddef>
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
#include "types/Converter.hpp"
#include "types/Json.hpp"

using bundle::Builder;
using bundle::Bundle;
using bundle::EntryPath;
using std::invalid_argument;
using std::map;
using std::nullopt;
using std::optional;
using std::size_t;
using std::string;
using std::string_view;
using storage::IDataSource;
using storage::Identifier;
using types::Converter;
using types::Json;

namespace {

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

// MARK: JSON

Json json_of(const map<EntryPath, Bundle::File>& files) {
    Json::Object contents;
    Json::Object directory;

    for (const auto& [path, file] : files) {
        contents.emplace(path.to_string(), file.to_json());
    }

    directory.emplace("contents", std::move(contents));
    return directory;
}

} // namespace

namespace bundle {

Builder::Builder(IDataSource::Ptr store, size_t max_object_bytes)
    : m_writer(std::move(store), max_object_bytes) {}

void Builder::add(const string& path, const Data& content) {
    const auto reason = reason_to_skip(path);

    if (reason) {
        m_skipped_files.insert_or_assign(path, *reason);
        return;
    }

    m_files.insert_or_assign(EntryPath::parse(path), m_writer.store_file(content));
}

const Builder::ReasonsByPath& Builder::skipped_files() const noexcept {
    return m_skipped_files;
}

Identifier Builder::store_bundle() const {
    const auto text = json_of(m_files).to_ascii_string();

    return m_writer.store(Converter::bytes_of(text));
}

} // namespace bundle
