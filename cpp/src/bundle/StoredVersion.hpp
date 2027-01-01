#pragma once

#include <cstddef>
#include <optional>

#include "Bundle.hpp"
#include "Layers.hpp"
#include "PartWriter.hpp"
#include "Superseded.hpp"
#include "storage/Identifier.hpp"

namespace bundle {

// A directory's new version as it is stored: as a layer over the bundle it
// supersedes, holding only what differs, or else whole (BundleSpecification
// §4).
class StoredVersion {
public:
    // version has every entry, and names superseded among its versions. It is
    // stored whole when superseded is none, is stored encrypted, as a layer
    // would show its key, or sits where that is not known, and when a layer
    // would lie more than max_layers above the last bundle stored whole, or
    // reach more extensions than a reader follows. Throws
    // std::invalid_argument for a version that hides a path or has extensions,
    // and as StoredDirectory::store() does.
    [[nodiscard]] static StoredVersion store(const Bundle::Directory& version,
                                             const std::optional<Superseded>& superseded,
                                             const PartWriter& writer, std::size_t max_layers);

    [[nodiscard]] const storage::Identifier& identifier() const noexcept;
    [[nodiscard]] const Superseded::Layering& layering() const noexcept;
    // For the next version to be built from. entries are the version's.
    [[nodiscard]] Superseded expanded(Layers::Entries entries) const;

private:
    storage::Identifier m_identifier;
    Superseded::Layering m_layering;

    StoredVersion(storage::Identifier identifier, Superseded::Layering layering);
};

} // namespace bundle
