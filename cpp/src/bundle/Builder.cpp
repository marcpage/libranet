#include "Builder.hpp"

#include <cstddef>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "Bundle.hpp"
#include "EntryPath.hpp"
#include "StoredDirectory.hpp"
#include "logger/Logger.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"
#include "types/Converter.hpp"

using bundle::Builder;
using bundle::Bundle;
using bundle::EntryPath;
using bundle::StoredDirectory;
using std::invalid_argument;
using std::nullopt;
using std::optional;
using std::size_t;
using std::string;
using std::string_view;
using storage::IDataSource;
using storage::Identifier;
using types::Converter;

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
        lDebug << "Skipping a file:" << error.what();
        return error.what();
    }

    if (is_hidden(path)) {
        return "Hidden";
    }

    return nullopt;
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
    Bundle::Directory directory;

    directory.entries.insert(m_files.begin(), m_files.end());

    return StoredDirectory::store(std::move(directory), m_writer).identifier();
}

} // namespace bundle
