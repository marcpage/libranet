#pragma once

#include <mutex>
#include <optional>

#include "msg/AsyncChannel.hpp"
#include "protocol/JobsState.hpp"
#include "protocol/TasksState.hpp"

namespace config {

// The last report of each kind on the node's backup work. Make it before what
// posts them, as it hears only what is posted after.
class BackupReports {
public:
    BackupReports();

    // None before the first report.
    [[nodiscard]] std::optional<protocol::TasksState> tasks() const;
    [[nodiscard]] std::optional<protocol::JobsState> jobs() const;

    ~BackupReports() = default;

    // Its channel's thread holds this object, so it is neither copied nor
    // moved.
    BackupReports(const BackupReports&) = delete;
    BackupReports& operator=(const BackupReports&) = delete;
    BackupReports(BackupReports&&) = delete;
    BackupReports& operator=(BackupReports&&) = delete;

private:
    mutable std::mutex m_mutex;
    std::optional<protocol::TasksState> m_tasks; // Guarded by m_mutex
    std::optional<protocol::JobsState> m_jobs;   // Guarded by m_mutex

    // Made last, and so stopped first.
    msg::AsyncChannel m_channel;
};

} // namespace config
