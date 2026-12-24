#include "Reader.hpp"

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <variant>

#include "Bundle.hpp"
#include "Layers.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"
#include "types/Converter.hpp"

using bundle::Bundle;
using bundle::Layers;
using bundle::Reader;
using std::invalid_argument;
using std::nullopt;
using std::optional;
using std::scoped_lock;
using std::size_t;
using std::string;
using storage::IDataSource;
using storage::Identifier;
using types::Converter;

namespace {

// The bundle store holds under identifier, or none when it holds nothing
// there. Throws invalid_argument, naming identifier, when what is held is not
// a bundle, or is over limit bytes once decompressed.
optional<Bundle> stored_bundle(const IDataSource& store, const Identifier& identifier,
                               size_t limit) {
    const auto body = store.get(identifier);

    if (!body) {
        return nullopt;
    }

    const auto content = identifier.content_of(*body, limit);

    // Content stored as it is comes back whatever its size.
    if (!content || content->size() > limit) {
        throw invalid_argument("What is stored does not match its address, or holds over "
                               + std::to_string(limit) + " bytes: " + identifier.to_string());
    }

    try {
        return Bundle::parse(Converter::text_of(*content));
    } catch (const invalid_argument& error) {
        throw invalid_argument("Cannot read the bundle " + identifier.to_string() + ": "
                               + error.what());
    }
}

// Throws invalid_argument for a path that is not an algorithm and a hash
// alone. The path is not shown, since that of an extension stored encrypted
// has its key (BundleSpecification §7).
Identifier extension_identifier(const string& path) {
    if (std::count(path.begin(), path.end(), '/') > 1) {
        throw invalid_argument("An extension must be named by its algorithm and hash alone, "
                               "as one stored encrypted is not");
    }

    try {
        return Identifier::parse(path);
    } catch (const invalid_argument& error) {
        throw invalid_argument(string("Cannot tell what an extension's path names: ")
                               + error.what());
    }
}

// The entries of top with its extensions, read from store, overlaid, or the
// extensions store lacks.
Reader::Result read_directory(const IDataSource& store, const Bundle::Directory& top,
                              size_t limit) {
    const auto layers = Layers::resolve(top, [&store, limit](const string& path) {
        return stored_bundle(store, extension_identifier(path), limit);
    });
    const auto& lacked = layers.missing();

    if (lacked.empty()) {
        return std::make_shared<const Reader::Contents>(layers.entries());
    }

    Reader::Missing missing;
    std::transform(lacked.begin(), lacked.end(), std::back_inserter(missing),
                   extension_identifier);
    return missing;
}

Reader::Result read_bundle(const IDataSource& store, const Identifier& identifier, size_t limit) {
    const auto bundle = stored_bundle(store, identifier, limit);

    if (!bundle) {
        return Reader::Missing{identifier};
    }

    const auto& contents = bundle->contents();

    if (const auto* directory = std::get_if<Bundle::Directory>(&contents)) {
        return read_directory(store, *directory, limit);
    }

    if (const auto* file = std::get_if<Bundle::File>(&contents)) {
        return std::make_shared<const Reader::Contents>(*file);
    }

    if (const auto* locked = std::get_if<Bundle::PasswordProtected>(&contents)) {
        return std::make_shared<const Reader::Contents>(*locked);
    }

    throw invalid_argument("Neither a file nor a directory bundle: " + identifier.to_string());
}

} // namespace

namespace bundle {

Reader::Reader(IDataSource::Ptr store, Limits limits)
    : m_store(std::move(store))
    , m_limits(limits) {
    if (!m_store) {
        throw invalid_argument("Bundles are read from a store, and none was given");
    }

    if (0 == m_limits.bundle_bytes || 0 == m_limits.cached_bundles) {
        throw invalid_argument("The most bytes a bundle holds, and the most bundles cached, "
                               "must be at least 1");
    }
}

Reader::Result Reader::read(const Identifier& identifier) {
    const auto bundle_id = identifier.to_string();
    auto cached = _find_cached(bundle_id);

    if (cached) {
        return cached;
    }

    // Read without the lock held, so that a slow read does not hold up others.
    auto result = read_bundle(*m_store, identifier, m_limits.bundle_bytes);

    if (const auto* contents = std::get_if<ContentsPtr>(&result)) {
        _cache(bundle_id, *contents);
    }

    return result;
}

Reader::ContentsPtr Reader::_find_cached(const string& bundle_id) {
    const scoped_lock lock(m_mutex);
    const auto found =
        std::find_if(m_cached.begin(), m_cached.end(),
                     [&bundle_id](const auto& cached) { return cached.bundle_id == bundle_id; });

    if (found == m_cached.end()) {
        return nullptr;
    }

    m_cached.splice(m_cached.begin(), m_cached, found);
    return found->contents;
}

void Reader::_cache(const string& bundle_id, ContentsPtr contents) {
    const scoped_lock lock(m_mutex);

    // Another thread may have read it at the same time.
    m_cached.remove_if([&bundle_id](const auto& cached) { return cached.bundle_id == bundle_id; });
    m_cached.push_front({bundle_id, std::move(contents)});

    if (m_cached.size() > m_limits.cached_bundles) {
        m_cached.pop_back();
    }
}

} // namespace bundle
