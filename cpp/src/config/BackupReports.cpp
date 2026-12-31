#include "BackupReports.hpp"

#include <mutex>
#include <optional>
#include <vector>

#include "msg/Handler.hpp"
#include "msg/Message.hpp"
#include "protocol/JobsState.hpp"
#include "protocol/TasksState.hpp"

using config::BackupReports;
using msg::Handler;
using protocol::JobsState;
using protocol::TasksState;
using std::optional;
using std::scoped_lock;
using std::vector;

// The thread takes these events, which the node's backup work posts from
// other files, so nothing here would make their messages' virtual
// to_string(), which value_of() casts to.
template class msg::Message<TasksState>;
template class msg::Message<JobsState>;

namespace config {

BackupReports::BackupReports()
    : m_channel(vector<Handler>{
          Handler::of<TasksState>([this](const TasksState& tasks) {
              const scoped_lock lock(m_mutex);

              m_tasks = tasks;
          }),
          Handler::of<JobsState>([this](const JobsState& jobs) {
              const scoped_lock lock(m_mutex);

              m_jobs = jobs;
          }),
      }) {}

optional<TasksState> BackupReports::tasks() const {
    const scoped_lock lock(m_mutex);

    return m_tasks;
}

optional<JobsState> BackupReports::jobs() const {
    const scoped_lock lock(m_mutex);

    return m_jobs;
}

} // namespace config
