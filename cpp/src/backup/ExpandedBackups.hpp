#pragma once

#include <filesystem>
#include <memory>
#include <optional>
#include <string>

#include "bundle/Superseded.hpp"
#include "identity/BackupSecret.hpp"
#include "storage/Identifier.hpp"

namespace backup {

// The latest bundle of each folder kept backed up, expanded, so that the next
// backup need not read it back. Each is in a file of its own in backup_jobs/,
// in the data directory, protected as the bundle is, since it holds the names
// the bundle hides. The Python node reads and writes them too.
//
// Each job_id is a BackupRequest::job_id(), which is safe as a file's name.
class ExpandedBackups {
public:
    // Throws std::invalid_argument for no secret.
    ExpandedBackups(const std::filesystem::path& data_dir,
                    std::shared_ptr<identity::BackupSecret> secret);

    [[nodiscard]] std::filesystem::path file(const std::string& job_id) const;

    // The job's latest bundle, which latest must name. None when nothing is
    // kept, and, once logged, when what is kept cannot be read, is not opened
    // by the secret, or is another bundle, as one is after a crash before the
    // job was saved. Throws as BackupSecret::bytes() does.
    [[nodiscard]] std::optional<bundle::Superseded> load(const std::string& job_id,
                                                         const storage::Identifier& latest) const;
    // In place of any kept for the job. Throws std::runtime_error when it
    // cannot be written, and as BackupSecret::bytes() and
    // Superseded::to_json() do.
    void save(const std::string& job_id, const bundle::Superseded& expanded) const;
    // One that cannot be removed is logged, and left, since load() passes over
    // all but the latest.
    void remove(const std::string& job_id) const;

private:
    std::filesystem::path m_directory;
    std::shared_ptr<identity::BackupSecret> m_secret;
};

} // namespace backup
