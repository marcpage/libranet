#pragma once

#include <memory>
#include <mutex>
#include <string>
#include <variant>
#include <vector>

#include "Build.hpp"
#include "Export.hpp"
#include "Restore.hpp"
#include "Worker.hpp"
#include "identity/BackupSecret.hpp"
#include "msg/AsyncChannel.hpp"
#include "protocol/BuildRequest.hpp"
#include "protocol/ExportRequest.hpp"
#include "protocol/RestoreRequest.hpp"
#include "storage/AnnouncingStore.hpp"
#include "storage/DataStored.hpp"

namespace backup {

// Does what the operator asks for, one task at a time: each restore's pass once
// it is due, and otherwise builds and exports in the order asked. Each task is
// kept in memory only, and all of them are posted as protocol::TasksState at
// the start and whenever one changes.
class Tasks {
public:
    struct Settings {
        // Exports and restores keep to these too: no bundle larger, and
        // nothing into what builds ignore. Restores set the attributes that
        // builds record.
        Build::Settings build;
        Restore::Pace pace;
    };

    // Builds into build_store, and exports and restores from source_store, all
    // that the node serves. Nothing else should use either, as both are
    // stopped with this. secret opens the backups restored. Throws
    // std::invalid_argument for no store of either kind, or secret.
    Tasks(std::shared_ptr<storage::AnnouncingStore> build_store,
          std::shared_ptr<storage::AnnouncingStore> source_store,
          std::shared_ptr<identity::BackupSecret> secret, Settings settings);
    // Ends the task under way at the next object it stores or reads, and
    // starts no more. One waiting for room waits on, unless build_store's
    // StorageGate is stopped first.
    ~Tasks();

    // Its threads hold this object, so it is neither copied nor moved.
    Tasks(const Tasks&) = delete;
    Tasks& operator=(const Tasks&) = delete;
    Tasks(Tasks&&) = delete;
    Tasks& operator=(Tasks&&) = delete;

private:
    using Work = std::variant<std::shared_ptr<Build>, std::shared_ptr<Export>>;

    struct Task {
        std::string task_id; // Its build_id or export_id
        Work work;
        bool started = false;
    };

    struct RestoreTask {
        std::string restore_id;
        std::shared_ptr<Restore> restore;
    };

    std::shared_ptr<storage::AnnouncingStore> m_build_store;
    std::shared_ptr<storage::AnnouncingStore> m_source_store;
    std::shared_ptr<identity::BackupSecret> m_secret;
    Settings m_settings;
    std::mutex m_mutex;
    std::vector<Task> m_tasks;           // Guarded by m_mutex; in the order asked for
    std::vector<RestoreTask> m_restores; // Guarded by m_mutex; in the order asked for
    bool m_stopping = false;             // Guarded by m_mutex

    // Made after all it uses, and before the channel, which wakes it.
    Worker m_worker;
    msg::AsyncChannel m_channel;

    void _handle(const protocol::BuildRequest& request);
    void _handle(const protocol::ExportRequest& request);
    void _handle(const protocol::RestoreRequest& request);
    // Carries on each restore that waited for what was stored.
    void _handle_stored(const storage::DataStored& stored);
    // Puts task last, in place of any of the same kind and id.
    void _add(Task task);
    [[nodiscard]] Worker::Next _next();
    void _run(Build& build);
    void _run(Export& export_task);
    void _run(Restore& restore);
    void _lock_and_post_report();
    // While m_mutex is held, so that reports are posted in the order they
    // were true.
    void _post_report() const;
};

} // namespace backup
