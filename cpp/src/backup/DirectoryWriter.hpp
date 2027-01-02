#pragma once

#include <cstddef>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <utility>

#include "bundle/AttributeTransfer.hpp"
#include "bundle/Bundle.hpp"
#include "bundle/EntryPath.hpp"
#include "io/Descriptor.hpp"
#include "io/IgnoredPaths.hpp"
#include "protocol/OnConflict.hpp"
#include "storage/Arrivals.hpp"
#include "storage/IDataSource.hpp"

namespace backup {

// Writes a bundle's entries beneath one folder, and nowhere else, whatever the
// bundle holds: no symlink beneath the folder is followed. What is in the way
// is replaced only if on_conflict allows it, and a folder never is.
// Mistaken: cppcheck loses the constructor in files `using` the class.
// cppcheck-suppress noConstructor
class DirectoryWriter {
public:
    // What the store lacks of an entry, which is placed only when that is
    // none.
    using MissingParts = storage::IDataSource::Identifiers;
    // How many entries each extended attribute was not set on, by its name and
    // why.
    using UnsetAttributeCounts = std::map<std::pair<std::string, std::string>, std::size_t>;

    // Makes folder, and those above it, where missing. A symlink may lead to
    // it. arrivals must outlive this. Throws std::system_error when folder is
    // or lies within an ignored path, or cannot be made or opened, and
    // std::invalid_argument for no store.
    DirectoryWriter(const std::filesystem::path& folder,
                    protocol::OnConflict::Behavior on_conflict, storage::IDataSource::Ptr store,
                    storage::Arrivals& arrivals, io::IgnoredPaths ignored,
                    bundle::AttributeTransfer attribute_transfer);
    ~DirectoryWriter();

    // Each makes the folders path is in, where missing, and leaves nothing at
    // path when it throws, as it does std::system_error when something is in
    // the way, path is within an ignored one, or it cannot be written.

    // Throws std::invalid_argument for a part or a hash the node cannot read,
    // and std::runtime_error for a file that is not what its bundle says.
    [[nodiscard]] MissingParts place_file(const bundle::EntryPath& path,
                                          const bundle::Bundle::File& file);
    void place_symlink(const bundle::EntryPath& path, const bundle::Bundle::Symlink& symlink);
    // One already there is given the properties too. Its times last only until
    // something is placed in it. Throws std::invalid_argument for a part of an
    // extended attribute that does not match its address.
    [[nodiscard]] MissingParts place_directory(const bundle::EntryPath& path,
                                               const bundle::Bundle::Properties& properties);

    [[nodiscard]] const UnsetAttributeCounts& unset_attributes() const noexcept;

    DirectoryWriter(const DirectoryWriter&) = delete;
    DirectoryWriter& operator=(const DirectoryWriter&) = delete;
    DirectoryWriter(DirectoryWriter&&) = delete;
    DirectoryWriter& operator=(DirectoryWriter&&) = delete;

private:
    // As above.
    // cppcheck-suppress uninitMemberVarNoCtor
    bool m_may_overwrite;
    io::IgnoredPaths m_ignored;
    bundle::AttributeTransfer m_attribute_transfer;
    storage::IDataSource::Ptr m_store;
    // As above.
    // cppcheck-suppress uninitMemberVarNoCtor
    storage::Arrivals* m_arrivals;
    UnsetAttributeCounts m_unset_attribute_counts;

    std::unique_ptr<io::Descriptor> m_top_folder;
    // The folder last written in, as the next entry is most often in it too,
    // and its path beneath the top. None when that is the top.
    std::unique_ptr<io::Descriptor> m_last_folder;
    std::string m_last_folder_path;

    [[nodiscard]] int _folder_at(const std::string& path);
    [[nodiscard]] std::unique_ptr<io::Descriptor> _subfolder(int parent, const std::string& name,
                                                             const std::string& path) const;
    [[nodiscard]] MissingParts _set_properties(int descriptor, const std::string& path,
                                               const bundle::Bundle::Properties& properties);
};

} // namespace backup
