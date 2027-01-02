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
    // Paths from the folder, which may not be UTF-8.
    using ReasonsByPath = std::map<std::string, std::string>;

    // Whether a file recorded without its parts' sizes is read and stored
    // again, to record them, as a bundle that is served needs, or may be kept
    // as it is.
    enum class PartSizes : std::uint8_t {
        Required,
        Optional,
    };

    struct Result {
        Bundle::Entries entries;
        // Each path left out, and why. What is in a folder left out is not
        // named.
        ReasonsByPath skipped;
    };

    // Files' parts, and extended attributes too large for the bundle, are
    // stored by writer.
    DirectoryBuilder(PartWriter writer, AttributeTransfer attribute_transfer,
                     PartSizes part_sizes = PartSizes::Required);

    // The entries are not stored. Those of the bundle being superseded are
    // previous: a file whose size, modification time, and permissions are as
    // recorded there is kept without being read, and one whose bytes are,
    // without being stored, if its parts are stored as writer stores them.
    // What is ignored is passed over. Throws std::system_error when folder
    // cannot be listed, or is or lies within what is ignored, and when a file
    // fails partway through being read. Throws what the writer's store does.
    [[nodiscard]] Result build(const std::filesystem::path& folder,
                               const io::IgnoredPaths& ignored,
                               const Bundle::Entries& previous = {}) const;

private:
    // cppcheck-suppress uninitMemberVarNoCtor
    PartWriter m_writer;
    AttributeTransfer m_attribute_transfer;
    // cppcheck-suppress uninitMemberVarNoCtor
    PartSizes m_part_sizes;
};

} // namespace bundle
