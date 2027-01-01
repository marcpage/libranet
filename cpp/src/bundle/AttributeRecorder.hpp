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

// Records the extended attributes of files and folders as a bundle holds them
// (BundleSpecification §2.4), and sets those a bundle records.
class AttributeRecorder {
public:
    using Patterns = std::vector<std::string>;
    using ReasonsByName = std::map<std::string, std::string>;
    using Missing = storage::IDataSource::Identifiers;
    // Each attribute that could not be set, and why, or else the parts the
    // store lacks.
    using Result = std::variant<ReasonsByName, Missing>;

    // The most a value held in the bundle itself may be. As the Python node's
    // is, since only nodes that choose alike build the same bundle.
    static constexpr std::size_t max_inline_bytes = 1024;
    // The most a value that is set may be, so that a bundle naming one part
    // over and over cannot take all the memory there is.
    static constexpr std::size_t max_value_bytes = 64UL * 1024 * 1024;

    // Attributes whose names match any of excluded, as a shell matches file
    // names, and case sensitively, are neither recorded nor set. Throws
    // std::invalid_argument for a pattern that holds a NUL.
    explicit AttributeRecorder(Patterns excluded);

    // Those of the file or folder at item, where a symlink is not followed.
    // Values over max_inline_bytes are stored by writer. None, which is
    // logged, when the name of any is not UTF-8. Throws std::system_error when
    // they cannot be read, and what writer does.
    [[nodiscard]] Bundle::ExtendedAttributes record(const std::filesystem::path& item,
                                                    const PartWriter& writer) const;
    // Each part of those of xattrs that are to be set that store lacks, once.
    // Throws std::invalid_argument, showing no key, for one the node cannot
    // read.
    [[nodiscard]] Missing missing_parts(const Bundle::ExtendedAttributes& xattrs,
                                        const storage::IDataSource& store) const;
    // Sets xattrs on what descriptor has open, or none of them when store
    // lacks any of their parts. Others may be left set when store lets go of
    // a part meanwhile, or this throws. Throws std::invalid_argument, showing
    // no key, for a part the node cannot read, or that does not match its
    // address. Throws what store throws.
    [[nodiscard]] Result set(int descriptor, const Bundle::ExtendedAttributes& xattrs,
                             const storage::IDataSource& store) const;

private:
    Patterns m_excluded;

    [[nodiscard]] bool _is_excluded(const std::string& name) const;
};

} // namespace bundle
