#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <string>

#include "AttributeTransfer.hpp"
#include "Bundle.hpp"
#include "PartWriter.hpp"
#include "io/IgnoredPaths.hpp"

namespace bundle {

// Builds a folder into a directory bundle's entries (BundleSpecification §3),
// the same ones as the Python node does on the same machine.
// Mistaken: cppcheck loses the constructor in files `using` the class.
// cppcheck-suppress noConstructor
class DirectoryBuilder {
public:
    // By path from the folder, which may not be UTF-8.
    using ReasonsByPath = std::map<std::string, std::string>;

    // Whether a file recorded without its parts' sizes is stored again to
    // record them, as serving the bundle needs, or may be kept as it is.
    enum class PartSizes : std::uint8_t {
        Required,
        Optional,
    };

    struct Result {
        Bundle::Entries entries;
        // A folder left out stands for all that is in it.
        ReasonsByPath skipped;
    };

    // writer stores files' parts, and extended attributes too large for the
    // bundle.
    DirectoryBuilder(PartWriter writer, AttributeTransfer attribute_transfer,
                     PartSizes part_sizes = PartSizes::Required);

    // previous are the entries of the bundle being superseded: a file with the
    // size, modification time, and permissions it has there is not read.
    // Throws std::system_error when folder cannot be listed, or is or lies
    // within what is ignored, and when reading a file fails partway. Throws
    // what the writer's store does.
    [[nodiscard]] Result build(const std::filesystem::path& folder,
                               const io::IgnoredPaths& ignored,
                               const Bundle::Entries& previous = {}) const;

private:
    // As above.
    // cppcheck-suppress uninitMemberVarNoCtor
    PartWriter m_writer;
    AttributeTransfer m_attribute_transfer;
    // As above.
    // cppcheck-suppress uninitMemberVarNoCtor
    PartSizes m_part_sizes;
};

} // namespace bundle
