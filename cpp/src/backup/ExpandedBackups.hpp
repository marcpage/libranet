#pragma once

#include <filesystem>
#include <memory>
#include <optional>
#include <string>

#include "bundle/ExpandedBundle.hpp"
#include "identity/BackupSecret.hpp"
#include "storage/Identifier.hpp"

namespace backup {

// The latest bundle of each backup job, expanded, so that the next backup need
// not read it back. Each has a file in backup_jobs/, in the data directory,
// protected as the bundle is. The Python node shares them. A job_id is a
// BackupRequest::job_id(), which is safe as a file's name.
class ExpandedBackups {
public:
    // Throws std::invalid_argument for no secret.
    ExpandedBackups(const std::filesystem::path& data_dir,
                    std::shared_ptr<identity::BackupSecret> secret);

    [[nodiscard]] std::filesystem::path file(const std::string& job_id) const;

    // The bundle kept for the job. None when there is none, and, once logged,
    // when it cannot be read, is not opened by the secret, or is not latest.
    // Throws as BackupSecret::bytes() does.
    [[nodiscard]] std::optional<bundle::ExpandedBundle>
    load(const std::string& job_id, const storage::Identifier& latest) const;
    // Throws std::runtime_error when it cannot be written, and as
    // BackupSecret::bytes() and ExpandedBundle::to_json() do.
    void save(const std::string& job_id, const bundle::ExpandedBundle& expanded) const;
    // One that cannot be removed is logged and left, as load() passes over it.
    void remove(const std::string& job_id) const;

private:
    std::filesystem::path m_directory;
    std::shared_ptr<identity::BackupSecret> m_secret;
};

} // namespace backup
