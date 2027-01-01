#pragma once

#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "Build.hpp"
#include "Worker.hpp"
#include "msg/AsyncChannel.hpp"
#include "protocol/BuildRequest.hpp"
#include "storage/AnnouncingStore.hpp"

namespace backup {

// Does what the operator asks for, one task at a time, in the order asked.
// Each task is kept in memory only, and all of them are posted as
// protocol::TasksState at the start and whenever one changes.
class Tasks {
public:
    // Builds into store, which nothing else should use, as it is stopped with
    // this. Throws std::invalid_argument for no store.
    Tasks(std::shared_ptr<storage::AnnouncingStore> store, Build::Settings settings);
    // Ends the task under way at the next object it stores, and starts no
    // more. One waiting for room waits on, unless store's Room is stopped
    // first.
    ~Tasks();

    // Its threads hold this object, so it is neither copied nor moved.
    Tasks(const Tasks&) = delete;
    Tasks& operator=(const Tasks&) = delete;
    Tasks(Tasks&&) = delete;
    Tasks& operator=(Tasks&&) = delete;

private:
    struct Task {
        std::string build_id;
        std::shared_ptr<Build> build;
        bool started = false;
    };

    std::shared_ptr<storage::AnnouncingStore> m_store;
    Build::Settings m_settings;
    std::mutex m_mutex;
    std::vector<Task> m_tasks; // Guarded by m_mutex; in the order asked for
    bool m_stopping = false;   // Guarded by m_mutex

    // Made after all it uses, and before the channel, which wakes it.
    Worker m_worker;
    msg::AsyncChannel m_channel;

    void _request(const protocol::BuildRequest& request);
    [[nodiscard]] Worker::Next _next();
    void _run(Build& build);
    void _report();
    // While m_mutex is held, so that reports are posted in the order they
    // were true.
    void _post_report() const;
};

} // namespace backup
