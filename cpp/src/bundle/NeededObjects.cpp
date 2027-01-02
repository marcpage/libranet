#include "NeededObjects.hpp"

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <variant>

#include "Bundle.hpp"
#include "Layers.hpp"
#include "Protection.hpp"
#include "Reader.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"

using bundle::Bundle;
using bundle::Layers;
using bundle::NeededObjects;
using bundle::Protection;
using bundle::Reader;
using std::copy_if;
using std::get_if;
using std::holds_alternative;
using std::inserter;
using std::invalid_argument;
using std::optional;
using std::set;
using std::size_t;
using std::string;
using std::transform;
using std::visit;
using storage::IDataSource;
using storage::Identifier;

namespace {

using Credentials = Protection::Credentials;
using IdentifierSet = set<Identifier>;

// Gathers what the parts of files and extended attributes are stored under.
// Visits an entry of any kind, so that a kind added later does not compile
// until what it needs is told here.
class PartCollector {
public:
    void operator()(const Bundle::File& file) {
        _add(file.parts());
        add_attributes(file.metadata().properties);
    }

    void operator()(const Bundle::DirectoryMarker& marker) {
        add_attributes(marker.properties);
    }

    // It has no parts, and no attributes are kept of it.
    void operator()(const Bundle::Symlink& /*symlink*/) const {}

    void add_attributes(const Bundle::Properties& properties) {
        for (const auto& [name, value] : properties.xattrs.by_name()) {
            if (const auto* paths = get_if<Bundle::CasPaths>(&value)) {
                _add(*paths);
            }
        }
    }

    [[nodiscard]] const IdentifierSet& identifiers() const noexcept {
        return m_identifiers;
    }

private:
    IdentifierSet m_identifiers;

    void _add(const Bundle::CasPaths& paths) {
        transform(paths.begin(), paths.end(), inserter(m_identifiers, m_identifiers.end()),
                  [](const string& path) {
            return Reader::identifier_of(Reader::parse_name(path));
        });
    }
};

// What a directory bundle needs besides itself.
struct DirectoryNeeds {
    IdentifierSet extensions;
    // Those the store lacks. Until there are none, parts are not looked for.
    IdentifierSet missing_extensions;
    IdentifierSet parts;
};

// Reads the extensions of directory with reader, opened with credentials.
// Throws invalid_argument for one that cannot be read.
DirectoryNeeds needs_of(const Bundle::Directory& directory, const Reader& reader,
                        const optional<Credentials>& credentials) {
    DirectoryNeeds needs;
    const auto layers = Layers::resolve(
        directory, [&needs, &reader, &credentials](const string& path) {
        const auto extension = Reader::parse_name(path);

        needs.extensions.insert(Reader::identifier_of(extension));
        return reader.read_stored(extension, credentials);
    });

    for (const auto& path : layers.missing()) {
        needs.missing_extensions.insert(Reader::identifier_of(Reader::parse_name(path)));
    }

    if (!needs.missing_extensions.empty()) {
        return needs;
    }

    PartCollector part_collector;

    part_collector.add_attributes(directory.properties);

    for (const auto& [path, entry] : layers.entries()) {
        visit(part_collector, entry);
    }

    needs.parts = part_collector.identifiers();
    return needs;
}

NeededObjects::Identifiers vector_of(const IdentifierSet& identifiers) {
    return {identifiers.begin(), identifiers.end()};
}

} // namespace

namespace bundle {

NeededObjects NeededObjects::of(const Reader::Name& name, const IDataSource::Ptr& store,
                                size_t max_bundle_bytes,
                                const optional<Credentials>& credentials) {
    Reader::Limits limits;
    limits.max_bundle_bytes = max_bundle_bytes;

    const Reader reader(store, limits);
    const auto& identifier = Reader::identifier_of(name);
    const auto top = reader.read_stored(name, credentials);

    if (!top) {
        return {{}, {identifier}};
    }

    const auto& contents = top->contents();

    if (holds_alternative<Bundle::PasswordProtected>(contents)) {
        throw invalid_argument("The bundle needs a password to be read: "
                               + identifier.to_string());
    }

    DirectoryNeeds needs;

    try {
        if (const auto* directory = get_if<Bundle::Directory>(&contents)) {
            needs = needs_of(*directory, reader, credentials);
        } else if (const auto* file = get_if<Bundle::File>(&contents)) {
            PartCollector part_collector;

            part_collector(*file);
            needs.parts = part_collector.identifiers();
        }
    } catch (const invalid_argument& error) {
        throw invalid_argument("Cannot tell what the bundle " + identifier.to_string()
                               + " needs: " + error.what());
    }

    auto missing = needs.missing_extensions;

    copy_if(needs.parts.begin(), needs.parts.end(), inserter(missing, missing.end()),
            [&store](const auto& part) { return !store->has(part); });

    if (!missing.empty()) {
        return {{}, vector_of(missing)};
    }

    IdentifierSet needed{identifier};

    needed.insert(needs.extensions.begin(), needs.extensions.end());
    needed.insert(needs.parts.begin(), needs.parts.end());
    return {vector_of(needed), {}};
}

const NeededObjects::Identifiers& NeededObjects::identifiers() const noexcept {
    return m_identifiers;
}

const NeededObjects::Identifiers& NeededObjects::missing() const noexcept {
    return m_missing;
}

NeededObjects::NeededObjects(Identifiers identifiers, Identifiers missing)
    : m_identifiers(std::move(identifiers))
    , m_missing(std::move(missing)) {}

} // namespace bundle
