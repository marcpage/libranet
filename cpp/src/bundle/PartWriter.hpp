#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

#include "Bundle.hpp"
#include "io/IReader.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"

namespace bundle {

// Stores what the node puts in a bundle, each object under its SHA-256, and
// only if the store lacks it. The parts of files, and of extended attributes,
// may be encrypted.
// Mistaken: cppcheck loses the constructors in files `using` the class.
// cppcheck-suppress noConstructor
class PartWriter {
public:
    using Data = storage::IDataSource::Data;

    // How parts are stored: as they are, or each encrypted under its own
    // SHA-256 (BundleSpecification §7).
    enum class PartEncryption : std::uint8_t {
        Plain,
        Encrypted,
    };

    // Files are cut into parts of max_object_bytes, less an AES block when
    // they are encrypted, and nothing larger is stored. Throws
    // std::invalid_argument for no store, or for max_object_bytes that leaves
    // no room for a part.
    PartWriter(storage::IDataSource::Ptr store, std::size_t max_object_bytes,
               PartEncryption part_encryption = PartEncryption::Plain);

    [[nodiscard]] std::size_t max_object_bytes() const noexcept;
    // Stores content, which is not encrypted even when parts are, compressed
    // unless that is no smaller. Throws std::logic_error if it is over
    // max_object_bytes even so.
    [[nodiscard]] storage::Identifier store(const Data& content) const;
    // Nothing, in place of what store() throws.
    [[nodiscard]] std::optional<storage::Identifier> try_store(const Data& content) const;
    // The file that is all reader gives, each of its parts stored, held in
    // memory one at a time. It records only what its bytes decide. An empty
    // one has no parts. Throws what reader does, which leaves the parts
    // before that stored.
    [[nodiscard]] Bundle::File store_file(io::IReader& reader) const;
    [[nodiscard]] Bundle::File store_file(const Data& content) const;
    // Whether parts, which a bundle names, are all stored as this stores them:
    // encrypted, or as they are. Not when the node cannot read one, which is
    // logged.
    [[nodiscard]] bool matches_encryption_of(const Bundle::CasPaths& parts) const;

private:
    storage::IDataSource::Ptr m_store;
    // cppcheck-suppress uninitMemberVarNoCtor
    std::size_t m_max_object_bytes;
    // cppcheck-suppress uninitMemberVarNoCtor
    PartEncryption m_part_encryption;

    [[nodiscard]] std::size_t _max_part_bytes() const noexcept;
    // Stores part, and gives the path a bundle names it by.
    [[nodiscard]] std::string _store_part(const Data& part) const;
};

} // namespace bundle
