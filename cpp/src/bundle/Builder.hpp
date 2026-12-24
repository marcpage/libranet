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
    // Why each path was left out, by path.
    using LeftOut = std::map<std::string, std::string>;

    // Files are cut into parts of max_object_bytes, and nothing larger is
    // stored. Throws std::invalid_argument for no store, or for
    // max_object_bytes of zero.
    Builder(storage::IDataSource::Ptr store, std::size_t max_object_bytes);

    // Stores the file's parts, in place of any file added at path before. A
    // path that a bundle cannot hold, or with a hidden segment, one starting
    // with ".", is left out instead.
    void add(const std::string& path, const Data& content);
    // Stores the bundle of the files added, and names it. Throws
    // std::logic_error if it is over max_object_bytes even compressed.
    [[nodiscard]] storage::Identifier store_bundle() const;
    [[nodiscard]] const LeftOut& left_out() const noexcept;

private:
    storage::IDataSource::Ptr m_store;
    // Mistaken: cppcheck loses the constructors in files `using` the class.
    // cppcheck-suppress uninitMemberVarNoCtor
    std::size_t m_max_object_bytes;
    std::map<EntryPath, Bundle::File> m_files;
    LeftOut m_left_out;
};

} // namespace bundle
