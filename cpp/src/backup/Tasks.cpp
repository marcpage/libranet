#include "Tasks.hpp"

#include <algorithm>
#include <chrono>
#include <memory>
#include <mutex>
#include <optional>
#include <utility>
#include <variant>
#include <vector>

#include "Build.hpp"
#include "Export.hpp"
#include "Restore.hpp"
#include "Worker.hpp"
#include "identity/BackupSecret.hpp"
#include "logger/Logger.hpp"
#include "msg/Channel.hpp"
#include "msg/Handler.hpp"
#include "msg/Message.hpp"
#include "protocol/BuildRequest.hpp"
#include "protocol/ExportRequest.hpp"
#include "protocol/RestoreRequest.hpp"
#include "protocol/TasksState.hpp"
#include "storage/AnnouncingStore.hpp"
#include "storage/DataNotFound.hpp"
#include "storage/DataStored.hpp"
#include "types/Check.hpp"

using backup::Build;
using backup::Export;
using backup::Restore;
using backup::Tasks;
using backup::Worker;
using identity::BackupSecret;
using msg::Channel;
using msg::Handler;
using protocol::BuildRequest;
using protocol::ExportRequest;
using protocol::RestoreRequest;
using protocol::TasksState;
using std::find_if;
using std::holds_alternative;
using std::make_shared;
using std::remove_if;
using std::scoped_lock;
using std::shared_ptr;
using std::vector;
using std::visit;
using std::chrono::system_clock;
using storage::AnnouncingStore;
using storage::DataNotFound;
using storage::DataStored;
using types::Check;

// The thread takes these events, which other files post, so nothing here would
// make their messages' virtual to_string(), which value_of() casts to.
template class msg::Message<BuildRequest>;
template class msg::Message<ExportRequest>;
template class msg::Message<RestoreRequest>;
template class msg::Message<DataStored>;

namespace backup {

Tasks::Tasks(shared_ptr<AnnouncingStore> build_store, shared_ptr<AnnouncingStore> source_store,
             shared_ptr<BackupSecret> secret, Settings settings)
    : m_build_store(Check::present(std::move(build_store), "The backup tasks' store"))
    , m_source_store(Check::present(std::move(source_store), "The backup tasks' content"))
    , m_secret(Check::present(std::move(secret), "The backup tasks' secret"))
    , m_settings(std::move(settings))
    , m_worker([this] { return _next(); })
    , m_channel(vector<Handler>{
          Handler::of<BuildRequest>([this](const BuildRequest& request) { _handle(request); }),
          Handler::of<ExportRequest>([this](const ExportRequest& request) { _handle(request); }),
          Handler::of<RestoreRequest>([this](const RestoreRequest& request) {
              _handle(request);
          }),
          Handler::of<DataStored>([this](const DataStored& stored) { _handle_stored(stored); }),
      }) {
    _lock_and_post_report();
}

Tasks::~Tasks() {
    {
        const scoped_lock lock(m_mutex);

        m_stopping = true;

        // Before source_store is, so that it takes nothing refused for an
        // entry that cannot be restored.
        for (const auto& task : m_restores) {
            task.restore->stop();
        }
    }

    m_build_store->stop();
    m_source_store->stop();
}

void Tasks::_handle(const BuildRequest& request) {
    lInfo << "Building" << request.directory().to_string();
    _add({request.build_id(), make_shared<Build>(request, system_clock::now())});
}

void Tasks::_handle(const ExportRequest& request) {
    lInfo << "Exporting " + request.bundle().to_string() + " to " + request.archive().to_string();
    _add({request.export_id(), make_shared<Export>(request, system_clock::now())});
}

void Tasks::_handle(const RestoreRequest& request) {
    const auto what = request.bundle().to_string() + " into " + request.directory().to_string();
    const auto restore_id = request.restore_id();

    {
        const scoped_lock lock(m_mutex);
        const auto now = Restore::Clock::now();
        const auto known =
            find_if(m_restores.begin(), m_restores.end(), [&restore_id](const auto& other) {
            return other.restore_id == restore_id;
        });

        if (m_restores.end() != known && known->restore->ask_again(request, now)) {
            lInfo << "Carrying on restoring " + what;
        } else {
            lInfo << "Restoring " + what;

            if (m_restores.end() != known) {
                m_restores.erase(known);
            }

            m_restores.push_back({
                restore_id,
                make_shared<Restore>(request, system_clock::now(), m_settings.pace, now),
            });
        }

        _post_report();
    }

    m_worker.wake();
}

void Tasks::_handle_stored(const DataStored& stored) {
    {
        const scoped_lock lock(m_mutex);
        const auto now = Restore::Clock::now();
        bool is_awaited = false;

        for (const auto& task : m_restores) {
            is_awaited = task.restore->note_arrival(stored.identifier, now) || is_awaited;
        }

        if (!is_awaited) {
            return;
        }

        _post_report();
    }

    m_worker.wake();
}

void Tasks::_add(Task task) {
    {
        const scoped_lock lock(m_mutex);
        const auto is_same = [&task](const Task& other) {
            return other.work.index() == task.work.index() && other.task_id == task.task_id;
        };

        // One under way is no longer listed, but is still finished first.
        m_tasks.erase(remove_if(m_tasks.begin(), m_tasks.end(), is_same), m_tasks.end());
        m_tasks.push_back(std::move(task));
        _post_report();
    }

    m_worker.wake();
}

Worker::Next Tasks::_next() {
    const scoped_lock lock(m_mutex);

    if (m_stopping) {
        return Worker::Due();
    }

    Worker::Due due;
    shared_ptr<Restore> restore;

    for (const auto& task : m_restores) {
        const auto pass_due = task.restore->due_at();

        if (pass_due && (!due || *pass_due < *due)) {
            due = pass_due;
            restore = task.restore;
        }
    }

    if (due && *due <= Worker::Clock::now()) {
        return [this, restore] { _run(*restore); };
    }

    const auto next = find_if(m_tasks.begin(), m_tasks.end(),
                              [](const Task& task) { return !task.started; });

    if (m_tasks.end() == next) {
        return due;
    }

    next->started = true;
    return [this, work = next->work] {
        visit([this](const auto& task) { _run(*task); }, work);
    };
}

void Tasks::_run(Build& build) {
    build.mark_running();
    _lock_and_post_report();
    build.run(m_build_store, m_settings.build);
    _lock_and_post_report();
}

void Tasks::_run(Export& export_task) {
    const auto& build = m_settings.build;

    export_task.mark_running();
    _lock_and_post_report();
    export_task.run(m_source_store, {build.max_bundle_bytes, build.ignored});
    _lock_and_post_report();
}

void Tasks::_run(Restore& restore) {
    const auto& build = m_settings.build;

    restore.mark_running();
    _lock_and_post_report();

    const auto to_ask_for =
        restore.run(m_source_store, *m_secret,
                    {build.max_bundle_bytes, build.attribute_transfer, build.ignored},
                    Restore::Clock::now());

    for (const auto& identifier : to_ask_for) {
        Channel::post(DataNotFound{identifier});
    }

    _lock_and_post_report();
}

void Tasks::_lock_and_post_report() {
    const scoped_lock lock(m_mutex);

    _post_report();
}

void Tasks::_post_report() const {
    TasksState state;

    for (const auto& task : m_tasks) {
        const auto is_build = holds_alternative<shared_ptr<Build>>(task.work);
        auto& reports = is_build ? state.builds : state.exports;

        reports.push_back(visit([](const auto& work) { return work->report(); }, task.work));
    }

    for (const auto& task : m_restores) {
        state.restores.push_back(task.restore->report());
    }

    Channel::post(std::move(state));
}

} // namespace backup
