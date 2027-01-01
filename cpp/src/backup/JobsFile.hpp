#pragma once

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>

#include "protocol/BackupRequest.hpp"
#include "storage/Identifier.hpp"

namespace backup {

// backup_jobs.json, in the data directory: each folder kept backed up, and its
// latest backup. It is the only record of which bundle holds each folder, and
// the Python node reads and writes it too. Only one thread may save at a time.
class JobsFile {
public:
    // The file cannot be read, or does not hold jobs. what() names it.
    class Unreadable : public std::runtime_error {
    public:
        using std::runtime_error::runtime_error;
    };

    using Time = std::chrono::time_point<std::chrono::system_clock, std::chrono::microseconds>;

    // Where a bundle sits among update layers (BundleSpecification §4).
    struct Layering {
        // The layers beneath it, down to the last bundle stored whole.
        std::size_t layer_count = 0;
        // The distinct extensions a reader follows from it, those layers among
        // them.
        std::size_t extension_count = 0;
    };

    struct Latest {
        storage::Identifier bundle;
        Time made_at;
        // Of the bundle's entries, without the versions it supersedes, to tell
        // whether the folder has changed when the bundle cannot be read.
        std::string entries_digest;
        // The paths the bundle leaves out.
        std::size_t skipped_count = 0;
        // None when it is not known, as for a bundle from before layers were
        // written.
        std::optional<Layering> layering;
    };

    struct Job {
        protocol::BackupRequest request;
        // None until the folder is first backed up.
        std::optional<Latest> latest;
    };

    // By BackupRequest::job_id().
    using Jobs = std::map<std::string, Job>;

    explicit JobsFile(const std::filesystem::path& data_dir);

    [[nodiscard]] const std::filesystem::path& file() const noexcept;

    // None when there is no file. Throws Unreadable.
    [[nodiscard]] Jobs load() const;
    // In place of every job in the file. Throws Unreadable, and leaves the file
    // as it is, when load() would, std::logic_error for jobs that load() could
    // not read back, and std::runtime_error when the file cannot be written.
    void save(const Jobs& jobs) const;

private:
    std::filesystem::path m_file;
};

} // namespace backup
