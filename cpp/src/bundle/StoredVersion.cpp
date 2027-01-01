#include "StoredVersion.hpp"

#include <cstddef>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <utility>
#include <variant>

#include "Bundle.hpp"
#include "Layers.hpp"
#include "PartWriter.hpp"
#include "StoredDirectory.hpp"
#include "Superseded.hpp"
#include "logger/Logger.hpp"
#include "storage/Identifier.hpp"

using bundle::Bundle;
using bundle::Layers;
using bundle::PartWriter;
using bundle::StoredDirectory;
using bundle::StoredVersion;
using bundle::Superseded;
using std::get_if;
using std::invalid_argument;
using std::logic_error;
using std::nullopt;
using std::optional;
using std::size_t;
using std::string_view;
using storage::Identifier;

namespace {

using Layering = Superseded::Layering;

struct StoredLayer {
    Identifier identifier;
    Layering layering;
};

// Throws invalid_argument for a version that extends another, or hides a path.
Layers::Entries entries_of(const Bundle::Directory& version) {
    Layers::Entries entries;

    if (!version.extensions.empty()) {
        throw invalid_argument("A new version must hold every entry, not extend a bundle");
    }

    for (const auto& [path, entry] : version.entries) {
        if (!entry) {
            throw invalid_argument("A new version must not hide a path: " + path.to_string());
        }

        entries.emplace_hint(entries.end(), path, *entry);
    }

    return entries;
}

// Where a layer over superseded sits when it is not split. It lists as its
// extensions that bundle, then each beneath it, so that a node lacking them
// can ask for them all at once. None where no layer may be written over it.
optional<Layering> layering_over(const Superseded& superseded, size_t max_layers) {
    const auto* const identifier = get_if<Identifier>(&superseded.name());
    const auto& below = superseded.layering();

    // One stored encrypted is named with its key, which a layer would show.
    if (nullptr == identifier
        || !below
        || below->beneath.size() >= max_layers
        || below->extension_count >= Layers::max_extensions) {
        return nullopt;
    }

    Layering layering{{identifier->to_string()}, below->extension_count + 1};

    layering.beneath.insert(layering.beneath.end(), below->beneath.begin(), below->beneath.end());
    return layering;
}

// None when the layer may not be written, or cannot be stored.
optional<StoredLayer> store_layer(const Bundle::Directory& version, const Layers::Entries& entries,
                                  const Superseded& superseded, const PartWriter& writer,
                                  size_t max_layers, optional<string_view> password) {
    auto layering = layering_over(superseded, max_layers);

    if (!layering) {
        return nullopt;
    }

    Bundle::Directory layer;

    layer.entries = superseded.changes(entries);
    layer.versions = version.versions;
    layer.extensions = layering->beneath;
    layer.properties = version.properties;

    // What it lists is counted among what a reader follows already, so only
    // its chunks add to that.
    const auto max_extensions =
        Layers::max_extensions - layering->extension_count + layering->beneath.size();

    try {
        const auto stored =
            StoredDirectory::store(std::move(layer), writer, password, max_extensions);

        layering->extension_count += stored.chunk_count();
        return StoredLayer{stored.identifier(), *std::move(layering)};
    } catch (const logic_error& error) {
        // Storing the version whole may still do, and throws again if not.
        lDebug << "Could not store a version as a layer:" << error.what();
        return nullopt;
    }
}

} // namespace

namespace bundle {

StoredVersion StoredVersion::store(const Bundle::Directory& version,
                                   const optional<Superseded>& superseded,
                                   const PartWriter& writer, size_t max_layers,
                                   optional<string_view> password) {
    const auto entries = entries_of(version);

    if (superseded) {
        auto layer = store_layer(version, entries, *superseded, writer, max_layers, password);

        if (layer) {
            return {std::move(layer->identifier), std::move(layer->layering)};
        }
    }

    const auto whole = StoredDirectory::store(version, writer, password);

    return {whole.identifier(), {{}, whole.chunk_count()}};
}

const Identifier& StoredVersion::identifier() const noexcept {
    return m_identifier;
}

const Superseded::Layering& StoredVersion::layering() const noexcept {
    return m_layering;
}

Superseded StoredVersion::expanded(Layers::Entries entries) const {
    return {m_identifier, std::move(entries), m_layering};
}

StoredVersion::StoredVersion(Identifier identifier, Superseded::Layering layering)
    : m_identifier(std::move(identifier))
    , m_layering(std::move(layering)) {}

} // namespace bundle
