#pragma once

#include <cstddef>
#include <optional>

#include "Bundle.hpp"
#include "io/IReader.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"

namespace bundle {

// Stores what the node puts in a bundle, each object under its SHA-256, and
// only if the store lacks it.
// Mistaken: cppcheck loses the constructors in files `using` the class.
// cppcheck-suppress noConstructor
class PartWriter {
public:
    using Data = storage::IDataSource::Data;

    // Files are cut into parts of max_object_bytes, and nothing larger is
    // stored. Throws std::invalid_argument for no store, or for
    // max_object_bytes of zero.
    PartWriter(storage::IDataSource::Ptr store, std::size_t max_object_bytes);

    [[nodiscard]] std::size_t max_object_bytes() const noexcept;
    // Stores content, compressed unless that is no smaller. Throws
    // std::logic_error if it is over max_object_bytes even so.
    [[nodiscard]] storage::Identifier store(const Data& content) const;
    // Nothing, in place of what store() throws.
    [[nodiscard]] std::optional<storage::Identifier> try_store(const Data& content) const;
    // The file that is all reader gives, each of its parts stored, held in
    // memory one at a time. It records only what its bytes decide. An empty
    // one has no parts. Throws what reader does, which leaves the parts
    // before that stored.
    [[nodiscard]] Bundle::File store_file(io::IReader& reader) const;
    [[nodiscard]] Bundle::File store_file(const Data& content) const;

private:
    storage::IDataSource::Ptr m_store;
    // cppcheck-suppress uninitMemberVarNoCtor
    std::size_t m_max_object_bytes;
};

} // namespace bundle
