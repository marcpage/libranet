#pragma once

#include <cstddef>
#include <optional>

#include "Protection.hpp"
#include "Reader.hpp"
#include "storage/IDataSource.hpp"

namespace bundle {

// Every object a bundle needs to be served or restored where nothing else is
// held: the bundle, each extension it reaches, and each part of the files and
// extended attributes left once those are overlaid. What it supersedes is not
// needed, nor are the parts of what a layer above hides.
class NeededObjects {
public:
    using Identifiers = storage::IDataSource::Identifiers;

    // What name needs, from what store holds. Each bundle is read to at most
    // max_bundle_bytes once decompressed, and is opened with credentials when
    // it is password-protected. Throws std::invalid_argument, saying why, but
    // showing no key or password, for no store, a limit of zero, a part whose
    // path names nothing the node can read, or a bundle that is not a file or
    // a directory, cannot be read, or is not opened. Throws what the store
    // throws, and std::bad_alloc if zlib runs out of memory.
    [[nodiscard]] static NeededObjects
    of(const Reader::Name& name, const storage::IDataSource::Ptr& store,
       std::size_t max_bundle_bytes,
       const std::optional<Protection::Credentials>& credentials = std::nullopt);

    // Each once, in order. Empty while any is missing.
    [[nodiscard]] const Identifiers& identifiers() const noexcept;
    // What the store lacks, each once, in order: the bundle, or else each
    // extension found to be missing, or else each part. More may be found once
    // those are held.
    [[nodiscard]] const Identifiers& missing() const noexcept;

private:
    Identifiers m_identifiers;
    Identifiers m_missing;

    NeededObjects(Identifiers identifiers, Identifiers missing);
};

} // namespace bundle
