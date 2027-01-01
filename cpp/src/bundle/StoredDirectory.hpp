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
// otherwise with its entries split into chunks, each a directory bundle that
// it extends (BundleSpecification §4). A directory that changes a little
// keeps most of its chunks.
// Mistaken: cppcheck loses the constructor in files `using` the class.
// cppcheck-suppress noConstructor
class StoredDirectory {
public:
    // Protects it, and each of its chunks, with password when there is one, as
    // Protection::protect() does, but not the parts its entries name. Throws
    // std::logic_error for a directory needing more than max_extensions, its
    // chunks and its own, before anything is stored, and for one with an entry
    // that does not fit in an object even alone, which leaves the chunks
    // before it stored.
    [[nodiscard]] static StoredDirectory
    store(Bundle::Directory directory, const PartWriter& writer,
          std::optional<std::string_view> password = std::nullopt,
          std::size_t max_extensions = Layers::max_extensions);

    // Of the bundle it is read back by.
    [[nodiscard]] const storage::Identifier& identifier() const noexcept;
    // Its first extensions are its chunks. None when it is stored whole.
    [[nodiscard]] std::size_t chunk_count() const noexcept;

private:
    storage::Identifier m_identifier;
    // cppcheck-suppress uninitMemberVarNoCtor
    std::size_t m_chunk_count;

    StoredDirectory(storage::Identifier identifier, std::size_t chunk_count);
};

} // namespace bundle
