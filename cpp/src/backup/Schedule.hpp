#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>

#include "Backup.hpp"
#include "ExpandedBackups.hpp"
#include "JobsFile.hpp"
#include "Worker.hpp"
#include "identity/BackupSecret.hpp"
#include "msg/AsyncChannel.hpp"
#include "protocol/BackupRequest.hpp"
#include "protocol/JobRemoved.hpp"
#include "protocol/RunRequested.hpp"
#include "storage/AnnouncingStore.hpp"
#include "types/Json.hpp"

namespace backup {

// Keeps the folder of each backup job backed up, looking at one at a time.
// Every job is posted as protocol::JobsState at the start and whenever one
// changes. A jobs file that cannot be read is logged, and posted in place of
// the jobs, and then nothing is backed up and every request is refused.
class Schedule {
public:
    using Milliseconds = std::chrono::milliseconds;

    struct Settings {
        // The Python node's default.
        static constexpr Milliseconds default_interval_ms = std::chrono::hours(1);

        Backup::Settings backup;
        // backup.interval_seconds, for a job that gives none of its own.
        Milliseconds interval_ms = default_interval_ms;
    };

    // Backs up into store, which nothing else should use, as it is stopped
    // with this. Nothing else may save the jobs in data_dir. Throws
    // std::invalid_argument for no store or secret, and unless the interval is
    // more than zero.
    Schedule(std::shared_ptr<storage::AnnouncingStore> store, const std::filesystem::path& data_dir,
             std::shared_ptr<identity::BackupSecret> secret, Settings settings);
    // Ends the backup under way at the next object it stores, and starts no
    // more. One waiting for room waits on, unless store's StorageGate is
    // stopped first.
    ~Schedule();

    // Its threads hold this object, so it is neither copied nor moved.
    Schedule(const Schedule&) = delete;
    Schedule& operator=(const Schedule&) = delete;
    Schedule(Schedule&&) = delete;
    Schedule& operator=(Schedule&&) = delete;

private:
    enum class Status : std::uint8_t {
        Waiting,
        Running,
        Failed,
    };

    // How a job's looks go, since the node started.
    struct Progress {
        // At once, until it is first looked at.
        Worker::Clock::time_point due = Worker::Clock::time_point::min();
        bool requested = false;
        // Mistaken: cppcheck loses the initializer in files `using` the class.
        // cppcheck-suppress uninitMemberVarNoCtor
        Status status = Status::Waiting;
        std::optional<std::string> error;
        std::optional<JobsFile::Time> checked_at;
    };

    // One look at a job's folder, and the job as it was when it began.
    struct Look {
        std::string job_id;
        JobsFile::Job job;
        // Tells the job from one of the same folder that is configured after
        // it is removed.
        std::shared_ptr<Progress> progress;
        JobsFile::Time began_at;
        Backup::Publish publish = Backup::Publish::ContentChanges;
    };

    Settings m_settings;
    std::shared_ptr<identity::BackupSecret> m_secret;
    std::shared_ptr<storage::AnnouncingStore> m_store;
    JobsFile m_jobs_file;
    ExpandedBackups m_expanded_backups;
    std::mutex m_mutex;
    bool m_running = false; // Guarded by m_mutex; whether looks may begin
    // Why the jobs cannot be read. Never changed once the threads start.
    std::optional<std::string> m_load_error;
    // One for each of m_jobs. It and what it points to are guarded by m_mutex.
    std::map<std::string, std::shared_ptr<Progress>> m_progress;
    JobsFile::Jobs m_jobs; // Guarded by m_mutex; as they are in m_jobs_file

    // Made after all it uses, and before the channel, which wakes it.
    Worker m_worker;
    msg::AsyncChannel m_channel;

    // The jobs in m_jobs_file, with m_progress filled in for them, or none, and
    // m_load_error.
    [[nodiscard]] JobsFile::Jobs _load_jobs();

    void _configure(const protocol::BackupRequest& request);
    void _remove(const protocol::JobRemoved& removed);
    void _request_run(const protocol::RunRequested& run);
    // Whether the jobs could not be read, which refuses what is asked for.
    [[nodiscard]] bool _is_refused(const std::string& request) const;

    [[nodiscard]] Worker::Next _next();
    void _look_at(const Look& look);
    void _back_up(const Look& look);
    void _save_latest(const Look& look, const JobsFile::Latest& latest);
    void _finish(const Look& look, std::optional<std::string> error);

    // Each of these is called while m_mutex is held.

    [[nodiscard]] Look _begin(const std::string& job_id);
    // Whether the job looked at was not removed since.
    [[nodiscard]] bool _is_still_configured(const Look& look) const;
    // Saves jobs, and only then has them in place of m_jobs.
    void _save_jobs(JobsFile::Jobs jobs);
    [[nodiscard]] Milliseconds _interval_of(const JobsFile::Job& job) const;
    // So that reports are posted in the order they were true.
    void _post_report() const;
    [[nodiscard]] types::Json _report_on(const std::string& job_id,
                                         const JobsFile::Job& job) const;
    [[nodiscard]] static std::string_view _name_of(Status status);
};

} // namespace backup
