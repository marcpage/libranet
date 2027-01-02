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

// Stores what the node puts in a bundle, unless the store has it. The parts of
// files, and of extended attributes, may be encrypted.
// Mistaken: cppcheck loses the constructors in files `using` the class.
// cppcheck-suppress noConstructor
class PartWriter {
public:
    using Data = storage::IDataSource::Data;

    // As they are, or each under its own SHA-256 (BundleSpecification §7).
    enum class PartEncryption : std::uint8_t {
        Plain,
        Encrypted,
    };

    // Nothing larger than max_object_bytes is stored, and files are cut into
    // parts to fit. Throws std::invalid_argument for no store, or for a
    // max_object_bytes that leaves no room for a part.
    PartWriter(storage::IDataSource::Ptr store, std::size_t max_object_bytes,
               PartEncryption part_encryption = PartEncryption::Plain);

    [[nodiscard]] std::size_t max_object_bytes() const noexcept;
    // Stores content compressed, unless that is no smaller, and never
    // encrypted. Throws std::logic_error if it is over max_object_bytes even
    // so.
    [[nodiscard]] storage::Identifier store(const Data& content) const;
    // Nothing where store() throws std::logic_error.
    [[nodiscard]] std::optional<storage::Identifier> try_store(const Data& content) const;
    // Stores all that reader gives, holding one part in memory at a time.
    // Throws what reader does, which leaves the parts before that stored.
    [[nodiscard]] Bundle::File store_file(io::IReader& reader) const;
    [[nodiscard]] Bundle::File store_file(const Data& content) const;
    // Whether parts, as a bundle names them, are all encrypted, or all not, as
    // this stores them. False, which is logged, when the node cannot read one.
    [[nodiscard]] bool matches_encryption_of(const Bundle::CasPaths& parts) const;

private:
    storage::IDataSource::Ptr m_store;
    // As above.
    // cppcheck-suppress uninitMemberVarNoCtor
    std::size_t m_max_object_bytes;
    // As above.
    // cppcheck-suppress uninitMemberVarNoCtor
    PartEncryption m_part_encryption;

    [[nodiscard]] std::size_t _max_part_bytes() const noexcept;
    // The path a bundle names it by.
    [[nodiscard]] std::string _store_part(const Data& part) const;
};

} // namespace bundle
