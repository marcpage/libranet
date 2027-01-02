#pragma once

#include <cstddef>
#include <optional>
#include <string_view>

#include "Bundle.hpp"
#include "ExpandedBundle.hpp"
#include "Layers.hpp"
#include "PartWriter.hpp"
#include "storage/Identifier.hpp"

namespace bundle {

// A directory's new version as it is stored: as a layer over the bundle it
// supersedes, holding only what differs, or else whole (BundleSpecification
// §4).
class StoredVersion {
public:
    // version must have every entry, and name superseded among its versions.
    // superseded must be protected with the same password, if any, as a reader
    // opens both with one. Throws std::invalid_argument for a version that
    // hides a path or has extensions, and as StoredDirectory::store() does.
    [[nodiscard]] static StoredVersion store(const Bundle::Directory& version,
                                             const std::optional<ExpandedBundle>& superseded,
                                             const PartWriter& writer, std::size_t max_layers,
                                             std::optional<std::string_view> password =
                                                 std::nullopt);

    [[nodiscard]] const storage::Identifier& identifier() const noexcept;
    [[nodiscard]] const ExpandedBundle::Layering& layering() const noexcept;
    // For the next version to be built from. entries are this version's.
    [[nodiscard]] ExpandedBundle expanded(Layers::Entries entries) const;

private:
    storage::Identifier m_identifier;
    ExpandedBundle::Layering m_layering;

    StoredVersion(storage::Identifier identifier, ExpandedBundle::Layering layering);
};

} // namespace bundle
