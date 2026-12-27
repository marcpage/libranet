#pragma once

#include <cstddef>
#include <map>
#include <string>

#include "Bundle.hpp"
#include "EntryPath.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"

namespace bundle {

// Builds a directory bundle that records only what its files' paths and bytes
// decide, so that the same files make the same bundle on every node, whether
// in C++ or Python.
// cppcheck-suppress noConstructor
class Builder {
public:
    using Data = storage::IDataSource::Data;
    using ReasonsByPath = std::map<std::string, std::string>;

    // Files are cut into parts of max_object_bytes, and nothing larger is
    // stored. Throws std::invalid_argument for no store, or for
    // max_object_bytes of zero.
    Builder(storage::IDataSource::Ptr store, std::size_t max_object_bytes);

    // Stores the file's parts, in place of any file added at path before. A
    // file is skipped, so that the bundle does not have it, if a bundle cannot
    // hold its path, or if it is hidden: a segment of its path starts with
    // ".".
    void add(const std::string& path, const Data& content);
    // Each file add() skipped, and why, as {".DS_Store", "Hidden"}.
    [[nodiscard]] const ReasonsByPath& skipped_files() const noexcept;
    // Stores the bundle of the files added, and names it. Throws
    // std::logic_error if it is over max_object_bytes even compressed.
    [[nodiscard]] storage::Identifier store_bundle() const;

private:
    storage::IDataSource::Ptr m_store;
    // Mistaken: cppcheck loses the constructors in files `using` the class.
    // cppcheck-suppress uninitMemberVarNoCtor
    std::size_t m_max_object_bytes;
    std::map<EntryPath, Bundle::File> m_files;
    ReasonsByPath m_skipped_files;
};

} // namespace bundle
