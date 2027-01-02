#pragma once

#include <cstddef>
#include <optional>
#include <string_view>

#include "Bundle.hpp"
#include "Layers.hpp"
#include "PartWriter.hpp"
#include "storage/Identifier.hpp"

namespace bundle {

// A directory bundle as it is stored: whole if it fits in one object, and
// otherwise split into chunks, each a directory bundle that it extends
// (BundleSpecification §4). A small change leaves most chunks the same.
// Mistaken: cppcheck loses the constructor in files `using` the class.
// cppcheck-suppress noConstructor
class StoredDirectory {
public:
    // password protects it and its chunks, but not the parts its entries name.
    // Throws std::logic_error when it needs more than max_extensions, its
    // chunks and its own, or has an entry too large for an object, which may
    // leave some chunks stored.
    [[nodiscard]] static StoredDirectory
    store(Bundle::Directory directory, const PartWriter& writer,
          std::optional<std::string_view> password = std::nullopt,
          std::size_t max_extensions = Layers::max_extensions);

    [[nodiscard]] const storage::Identifier& identifier() const noexcept;
    // Zero when it is stored whole. Chunks come first among its extensions.
    [[nodiscard]] std::size_t chunk_count() const noexcept;

private:
    storage::Identifier m_identifier;
    // As above.
    // cppcheck-suppress uninitMemberVarNoCtor
    std::size_t m_chunk_count;

    StoredDirectory(storage::Identifier identifier, std::size_t chunk_count);
};

} // namespace bundle
