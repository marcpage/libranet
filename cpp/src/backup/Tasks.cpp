#include "Tasks.hpp"

#include <algorithm>
#include <memory>
#include <mutex>
#include <utility>
#include <vector>

#include "Build.hpp"
#include "Worker.hpp"
#include "logger/Logger.hpp"
#include "msg/Channel.hpp"
#include "msg/Handler.hpp"
#include "msg/Message.hpp"
#include "protocol/BuildRequest.hpp"
#include "protocol/TasksState.hpp"
#include "storage/AnnouncingStore.hpp"
#include "types/Check.hpp"

using backup::Build;
using backup::Tasks;
using backup::Worker;
using msg::Channel;
using msg::Handler;
using protocol::BuildRequest;
using protocol::TasksState;
using std::find_if;
using std::make_shared;
using std::remove_if;
using std::scoped_lock;
using std::shared_ptr;
using std::vector;
using storage::AnnouncingStore;
using types::Check;

// The thread takes this event, which other files post, so nothing here would
// make its message's virtual to_string(), which value_of() casts to.
template class msg::Message<BuildRequest>;

namespace backup {

Tasks::Tasks(shared_ptr<AnnouncingStore> store, Build::Settings settings)
    : m_store(Check::present(std::move(store), "The backup tasks' store"))
    , m_settings(std::move(settings))
    , m_worker([this] { return _next(); })
    , m_channel(vector<Handler>{
          Handler::of<BuildRequest>([this](const BuildRequest& request) { _request(request); }),
      }) {
    _report();
}

Tasks::~Tasks() {
    {
        const scoped_lock lock(m_mutex);

        m_stopping = true;
    }

    m_store->stop();
}

void Tasks::_request(const BuildRequest& request) {
    const auto build_id = request.build_id();
    auto build = make_shared<Build>(request, Build::Clock::now());

    lInfo << "Building" << request.directory().to_string();

    {
        const scoped_lock lock(m_mutex);
        const auto is_same = [&build_id](const Task& task) { return task.build_id == build_id; };

        // One under way is no longer listed, but is still finished first.
        m_tasks.erase(remove_if(m_tasks.begin(), m_tasks.end(), is_same), m_tasks.end());
        m_tasks.push_back({build_id, std::move(build)});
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
    return [this, build = next->build] { _run(*build); };
}

void Tasks::_run(Build& build) {
    build.begin();
    _report();
    build.run(m_store, m_settings);
    _report();
}

void Tasks::_report() {
    const scoped_lock lock(m_mutex);

    _post_report();
}

void Tasks::_post_report() const {
    TasksState state;

    state.builds.reserve(m_tasks.size());

    for (const auto& task : m_tasks) {
        state.builds.push_back(task.build->report());
    }

    Channel::post(std::move(state));
}

} // namespace backup
