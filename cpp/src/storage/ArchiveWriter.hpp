#pragma once

#include <filesystem>
#include <memory>
#include <set>

#include "IDataSource.hpp"
#include "Identifier.hpp"
#include "io/SafeWriteFile.hpp"

namespace storage {

// A new content archive, as ArchiveSource reads one. The same objects, put in
// the same order, make the same bytes. Without commit(), no archive is left.
class ArchiveWriter {
public:
    // Makes the directories file is to be in. Throws std::runtime_error when
    // they or the archive cannot be made.
    explicit ArchiveWriter(std::filesystem::path file);
    ~ArchiveWriter();

    // False when identifier's is already written. body is not checked against
    // identifier. Throws std::logic_error once committed, and
    // std::runtime_error, after which nothing more can be written or
    // committed, when it cannot be written.
    [[nodiscard]] bool put(const Identifier& identifier, const IDataSource::Data& body);

    // Moves the archive into place, over any file there. Throws
    // std::logic_error when already committed, and std::runtime_error when it
    // cannot be.
    void commit();

    ArchiveWriter(const ArchiveWriter&) = delete;
    ArchiveWriter& operator=(const ArchiveWriter&) = delete;
    ArchiveWriter(ArchiveWriter&&) = delete;
    ArchiveWriter& operator=(ArchiveWriter&&) = delete;

private:
    // Defined where miniz is included.
    class Zip;

    std::filesystem::path m_path;
    io::SafeWriteFile m_file;
    // None once the archive is finished, or could not be written.
    std::unique_ptr<Zip> m_zip;
    std::set<Identifier> m_written;
};

} // namespace storage
