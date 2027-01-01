#include "Tasks.hpp"

#include <algorithm>
#include <chrono>
#include <memory>
#include <mutex>
#include <utility>
#include <variant>
#include <vector>

#include "Build.hpp"
#include "Export.hpp"
#include "Worker.hpp"
#include "logger/Logger.hpp"
#include "msg/Channel.hpp"
#include "msg/Handler.hpp"
#include "msg/Message.hpp"
#include "protocol/BuildRequest.hpp"
#include "protocol/ExportRequest.hpp"
#include "protocol/TasksState.hpp"
#include "storage/AnnouncingStore.hpp"
#include "types/Check.hpp"

using backup::Build;
using backup::Export;
using backup::Tasks;
using backup::Worker;
using msg::Channel;
using msg::Handler;
using protocol::BuildRequest;
using protocol::ExportRequest;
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
using types::Check;

// The thread takes these events, which other files post, so nothing here would
// make their messages' virtual to_string(), which value_of() casts to.
template class msg::Message<BuildRequest>;
template class msg::Message<ExportRequest>;

namespace backup {

Tasks::Tasks(shared_ptr<AnnouncingStore> store, shared_ptr<AnnouncingStore> content,
             Settings settings)
    : m_store(Check::present(std::move(store), "The backup tasks' store"))
    , m_content(Check::present(std::move(content), "The backup tasks' content"))
    , m_settings(std::move(settings))
    , m_worker([this] { return _next(); })
    , m_channel(vector<Handler>{
          Handler::of<BuildRequest>([this](const BuildRequest& request) { _request(request); }),
          Handler::of<ExportRequest>([this](const ExportRequest& request) { _request(request); }),
      }) {
    _report();
}

Tasks::~Tasks() {
    {
        const scoped_lock lock(m_mutex);

        m_stopping = true;
    }

    m_store->stop();
    m_content->stop();
}

void Tasks::_request(const BuildRequest& request) {
    lInfo << "Building" << request.directory().to_string();
    _add({request.build_id(), make_shared<Build>(request, Build::Clock::now())});
}

void Tasks::_request(const ExportRequest& request) {
    lInfo << "Exporting " + request.bundle().to_string() + " to " + request.archive().to_string();
    _add({
        request.export_id(),
        make_shared<Export>(request, system_clock::now(), m_settings.max_bundle_bytes),
    });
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
    const auto next = find_if(m_tasks.begin(), m_tasks.end(),
                              [](const Task& task) { return !task.started; });

    if (m_stopping || m_tasks.end() == next) {
        return Worker::Due();
    }

    next->started = true;
    return [this, work = next->work] {
        visit([this](const auto& task) { _run(*task); }, work);
    };
}

void Tasks::_run(Build& build) {
    build.begin();
    _report();
    build.run(m_store, m_settings.build);
    _report();
}

void Tasks::_run(Export& exported) {
    exported.begin();
    _report();
    exported.run(m_content, m_settings.build.ignored);
    _report();
}

void Tasks::_report() {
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

    Channel::post(std::move(state));
}

} // namespace backup
