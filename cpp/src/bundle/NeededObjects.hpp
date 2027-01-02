#pragma once

#include <cstddef>
#include <optional>

#include "Protection.hpp"
#include "Reader.hpp"
#include "storage/IDataSource.hpp"

namespace bundle {

// Every object needed to serve or restore a bundle: itself, each extension it
// reaches, and each part of the files and extended attributes that no layer
// hides. Not the versions it supersedes.
class NeededObjects {
public:
    using Identifiers = storage::IDataSource::Identifiers;

    // max_bundle_bytes limits each bundle read, once decompressed. Throws
    // std::invalid_argument, showing no key or password, for no store, a limit
    // of zero, a part whose path the node cannot read, or a bundle that is no
    // file or directory, or cannot be read or opened. Throws what the store
    // throws, and std::bad_alloc if zlib runs out of memory.
    [[nodiscard]] static NeededObjects
    of(const Reader::Name& name, const storage::IDataSource::Ptr& store,
       std::size_t max_bundle_bytes,
       const std::optional<Protection::Credentials>& credentials = std::nullopt);

    // Each once, in order. Empty while any is missing.
    [[nodiscard]] const Identifiers& identifiers() const noexcept;
    // What the store lacks, each once, in order. More may be found missing
    // once these are held.
    [[nodiscard]] const Identifiers& missing() const noexcept;

private:
    Identifiers m_identifiers;
    Identifiers m_missing;

    NeededObjects(Identifiers identifiers, Identifiers missing);
};

} // namespace bundle
