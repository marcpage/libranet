#pragma once

#include <cstddef>
#include <filesystem>
#include <map>
#include <string>
#include <variant>
#include <vector>

#include "Bundle.hpp"
#include "PartWriter.hpp"
#include "storage/IDataSource.hpp"

namespace bundle {

// Records extended attributes in a bundle's form (BundleSpecification §2.4),
// and sets those a bundle records.
class AttributeTransfer {
public:
    using Patterns = std::vector<std::string>;
    using ReasonsByName = std::map<std::string, std::string>;
    using MissingParts = storage::IDataSource::Identifiers;
    // Why each attribute not set could not be, or else the parts the store
    // lacks.
    using Result = std::variant<ReasonsByName, MissingParts>;

    // The most a value kept in the bundle itself may be: the Python node's
    // limit, so that both build the same bundle.
    static constexpr std::size_t max_inline_bytes = 1024;
    // The most a value that is set may be, so that a bundle naming one part
    // over and over cannot use up all memory.
    static constexpr std::size_t max_value_bytes = 64UL * 1024 * 1024;

    // Attributes whose names match any of excluded, as a shell matches file
    // names, and case sensitively, are neither recorded nor set. Throws
    // std::invalid_argument for a pattern that holds a NUL.
    explicit AttributeTransfer(Patterns excluded);

    // Larger values are stored by writer. A symlink is not followed. None,
    // which is logged, when any name is not UTF-8. Throws std::system_error
    // when they cannot be read, and what writer does.
    [[nodiscard]] Bundle::ExtendedAttributes record(const std::filesystem::path& item,
                                                    const PartWriter& writer) const;
    // What set() needs that store lacks, each once. Throws
    // std::invalid_argument, showing no key, for a part the node cannot read.
    [[nodiscard]] MissingParts missing_parts(const Bundle::ExtendedAttributes& xattrs,
                                             const storage::IDataSource& store) const;
    // Sets none when store lacks any of their parts. Some may be left set when
    // store lets go of a part meanwhile, or this throws:
    // std::invalid_argument, showing no key, for a part the node cannot read,
    // or that does not match its address, and what store throws.
    [[nodiscard]] Result set(int descriptor, const Bundle::ExtendedAttributes& xattrs,
                             const storage::IDataSource& store) const;

private:
    Patterns m_excluded;
};

} // namespace bundle
