#include "Schedule.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include "Backup.hpp"
#include "JobsFile.hpp"
#include "Worker.hpp"
#include "identity/BackupSecret.hpp"
#include "logger/Logger.hpp"
#include "msg/Channel.hpp"
#include "msg/Handler.hpp"
#include "msg/Message.hpp"
#include "protocol/BackupMembers.hpp"
#include "protocol/BackupRequest.hpp"
#include "protocol/JobRemoved.hpp"
#include "protocol/JobsState.hpp"
#include "protocol/RunRequested.hpp"
#include "storage/AnnouncingStore.hpp"
#include "types/Check.hpp"
#include "types/Converter.hpp"
#include "types/Json.hpp"
#include "types/SharedSettings.hpp"

using backup::Backup;
using backup::JobsFile;
using backup::Schedule;
using backup::Worker;
using identity::BackupSecret;
using msg::Channel;
using msg::Handler;
using protocol::BackupRequest;
using protocol::bundle_member;
using protocol::directory_member;
using protocol::error_member;
using protocol::failed_status;
using protocol::interval_member;
using protocol::job_id_member;
using protocol::JobRemoved;
using protocol::JobsState;
using protocol::running_status;
using protocol::RunRequested;
using protocol::skipped_member;
using protocol::status_member;
using protocol::waiting_status;
using std::exception;
using std::int64_t;
using std::logic_error;
using std::make_shared;
using std::map;
using std::min;
using std::min_element;
using std::nullopt;
using std::optional;
using std::scoped_lock;
using std::shared_ptr;
using std::size_t;
using std::string;
using std::string_view;
using std::tuple;
using std::vector;
using std::chrono::duration;
using std::chrono::microseconds;
using std::chrono::system_clock;
using std::filesystem::path;
using storage::AnnouncingStore;
using types::backup_interval_setting;
using types::Check;
using types::Converter;
using types::Json;

// The thread takes these events, which other files post, so nothing here would
// make their messages' virtual to_string(), which value_of() casts to.
template class msg::Message<BackupRequest>;
template class msg::Message<JobRemoved>;
template class msg::Message<RunRequested>;

namespace {

using Seconds = duration<double>;

JobsFile::Time now() {
    return JobsFile::Time(
        std::chrono::floor<microseconds>(system_clock::now().time_since_epoch()));
}

// Whether a look that made latest leaves the job as it was. When its bundle
// was made and what is in it change only with the bundle.
bool is_unchanged(const JobsFile::Job& job, const JobsFile::Latest& latest) {
    return job.latest && job.latest->bundle == latest.bundle
           && job.latest->skipped_count == latest.skipped_count;
}

// held_back_count is how many entries differ from the bundle in metadata
// alone.
void log_backup(const JobsFile::Job& job, const Backup::Result& result, size_t held_back_count) {
    const auto& folder = job.request.directory().to_string();
    const auto bundle = result.latest.bundle.to_string();

    for (const auto& [path, reason] : result.skipped) {
        lWarn << "Left" << path << "out of the backup of" << folder + ":" << reason;
    }

    if (!job.latest || job.latest->bundle != result.latest.bundle) {
        lInfo << "Backed up" << folder << "as" << bundle;
    } else if (held_back_count > 0) {
        lInfo << folder << "is unchanged since its backup" << bundle
              << "but for the metadata of" << held_back_count
              << "entries, held back until its content changes";
    } else {
        lInfo << folder << "is unchanged since its backup" << bundle;
    }
}

} // namespace

namespace backup {

Schedule::Schedule(shared_ptr<AnnouncingStore> store, const path& data_dir,
                   shared_ptr<BackupSecret> secret, Settings settings)
    : m_settings(std::move(settings))
    , m_secret(Check::present(std::move(secret), "The backup schedule's secret"))
    , m_store(Check::present(std::move(store), "The backup schedule's store"))
    , m_jobs_file(data_dir)
    , m_expanded_backups(data_dir, m_secret)
    , m_jobs(_load_jobs())
    , m_worker([this] { return _next(); })
    , m_channel(vector<Handler>{
          Handler::of<BackupRequest>([this](const BackupRequest& job) { _configure(job); }),
          Handler::of<JobRemoved>([this](const JobRemoved& removed) { _remove(removed); }),
          Handler::of<RunRequested>([this](const RunRequested& run) { _request_run(run); }),
      }) {
    (void)Check::positive(m_settings.interval_ms, backup_interval_setting);

    {
        const scoped_lock lock(m_mutex);

        _post_report();
        m_running = true;
    }

    m_worker.wake();
}

Schedule::~Schedule() {
    {
        const scoped_lock lock(m_mutex);

        m_running = false;
    }

    m_store->stop();
}

JobsFile::Jobs Schedule::_load_jobs() {
    try {
        auto jobs = m_jobs_file.load();

        for (const auto& [job_id, job] : jobs) {
            m_progress.emplace(job_id, make_shared<Progress>());
        }

        lInfo << "Keeping" << jobs.size() << "folders backed up";
        return jobs;
    } catch (const JobsFile::Unreadable& error) {
        lErr << "Nothing is backed up until the node is restarted:" << error.what();
        m_load_error = error.what();
    }

    return {};
}

// MARK: What is asked for

void Schedule::_configure(const BackupRequest& request) {
    if (_is_refused(string(request))) {
        return;
    }

    const auto job_id = request.job_id();

    {
        const scoped_lock lock(m_mutex);
        auto jobs = m_jobs;
        const auto [job, is_new] = jobs.try_emplace(job_id, JobsFile::Job{request, nullopt});

        job->second.request = request;
        _save_jobs(std::move(jobs));

        if (is_new) {
            m_progress.insert_or_assign(job_id, make_shared<Progress>());
        }

        m_progress.at(job_id)->due = Worker::Clock::now();
        _post_report();
    }

    lInfo << "Keeping" << request.directory().to_string() << "backed up as job" << job_id;
    m_worker.wake();
}

void Schedule::_remove(const JobRemoved& removed) {
    if (_is_refused(string(removed))) {
        return;
    }

    const scoped_lock lock(m_mutex);
    auto jobs = m_jobs;
    const auto job = jobs.find(removed.job_id);

    if (jobs.end() == job) {
        lInfo << "There is no backup job" << removed.job_id << "to remove";
        return;
    }

    const auto folder = job->second.request.directory().to_string();

    jobs.erase(job);
    _save_jobs(std::move(jobs));
    m_progress.erase(removed.job_id);
    m_expanded_backups.remove(removed.job_id);
    _post_report();
    lInfo << "No longer backing up" << folder;
}

void Schedule::_request_run(const RunRequested& run) {
    if (_is_refused(string(run))) {
        return;
    }

    {
        const scoped_lock lock(m_mutex);
        const auto found = m_progress.find(run.job_id);

        if (m_progress.end() == found) {
            lInfo << "There is no backup job" << run.job_id << "to run";
            return;
        }

        found->second->requested = true;
    }

    m_worker.wake();
}

bool Schedule::_is_refused(const string& request) const {
    if (m_load_error) {
        lWarn << "Refused the" << request << "since the backup jobs cannot be read";
    }

    return m_load_error.has_value();
}

// MARK: Looking at folders

Worker::Next Schedule::_next() {
    const scoped_lock lock(m_mutex);

    if (!m_running || m_progress.empty()) {
        return Worker::Due();
    }

    // One asked for goes first, and then the longest due.
    const auto next =
        min_element(m_progress.begin(), m_progress.end(), [](const auto& left, const auto& right) {
        return tuple(!left.second->requested, left.second->due)
               < tuple(!right.second->requested, right.second->due);
    });
    const auto& [job_id, progress] = *next;

    if (!progress->requested && progress->due > Worker::Clock::now()) {
        return progress->due;
    }

    return [this, look = _begin(job_id)] { _look_at(look); };
}

void Schedule::_look_at(const Look& look) {
    optional<string> failure;

    try {
        _back_up(look);
    } catch (const exception& error) {
        lWarn << "Could not back up" << look.job.request.directory().to_string() + ":"
              << error.what();
        failure = error.what();
    }

    _finish(look, std::move(failure));
}

void Schedule::_back_up(const Look& look) {
    const auto& [job_id, job, progress, began_at, publish] = look;
    auto expanded = job.latest ? m_expanded_backups.load(job_id, job.latest->bundle) : nullopt;
    auto held_back_count = expanded ? expanded->held_back().size() : 0;
    const auto result = Backup(job, std::move(expanded))
                            .run(m_store, m_secret->bytes(), m_settings.backup, began_at, publish);

    // Kept first, so that failing to keep it leaves the job with the bundle it
    // has.
    if (result.expanded) {
        m_expanded_backups.save(job_id, *result.expanded);
        held_back_count = result.expanded->held_back().size();
    }

    if (!is_unchanged(job, result.latest)) {
        _save_latest(look, result.latest);
    }

    log_backup(job, result, held_back_count);
}

void Schedule::_save_latest(const Look& look, const JobsFile::Latest& latest) {
    const scoped_lock lock(m_mutex);

    if (!_is_still_configured(look)) {
        return;
    }

    auto jobs = m_jobs;

    jobs.at(look.job_id).latest = latest;
    _save_jobs(std::move(jobs));
}

void Schedule::_finish(const Look& look, optional<string> error) {
    const scoped_lock lock(m_mutex);

    if (!_is_still_configured(look)) {
        // The look may have kept it since the job was removed.
        m_expanded_backups.remove(look.job_id);
        return;
    }

    auto& progress = *look.progress;

    progress.status = error ? Status::Failed : Status::Waiting;
    progress.error = std::move(error);
    progress.due =
        min(progress.due, Worker::Clock::now() + _interval_of(m_jobs.at(look.job_id)));
    _post_report();
}

Schedule::Look Schedule::_begin(const string& job_id) {
    const auto& progress = m_progress.at(job_id);
    Look look{job_id, m_jobs.at(job_id), progress, now()};

    if (progress->requested) {
        look.publish = Backup::Publish::AnyChange;
    }

    progress->requested = false;
    // Until the look ends, unless the job is configured again before that.
    progress->due = Worker::Clock::time_point::max();
    progress->status = Status::Running;
    progress->checked_at = look.began_at;
    _post_report();
    return look;
}

bool Schedule::_is_still_configured(const Look& look) const {
    const auto found = m_progress.find(look.job_id);

    return m_progress.end() != found && found->second == look.progress;
}

// MARK: The jobs

void Schedule::_save_jobs(JobsFile::Jobs jobs) {
    m_jobs_file.save(jobs);
    m_jobs = std::move(jobs);
}

Schedule::Milliseconds Schedule::_interval_of(const JobsFile::Job& job) const {
    return job.request.interval_ms().value_or(m_settings.interval_ms);
}

void Schedule::_post_report() const {
    // In the order of their folders, as the Python node lists them.
    map<string_view, Json> by_folder;
    JobsState state;

    for (const auto& [job_id, job] : m_jobs) {
        by_folder.emplace(job.request.directory().to_string(), _report_on(job_id, job));
    }

    state.jobs.reserve(by_folder.size());

    for (auto& [folder, report] : by_folder) {
        state.jobs.push_back(std::move(report));
    }

    state.error = m_load_error;
    Channel::post(std::move(state));
}

Json Schedule::_report_on(const string& job_id, const JobsFile::Job& job) const {
    const auto& progress = *m_progress.at(job_id);
    const auto& checked_at = progress.checked_at;
    const auto& latest = job.latest;

    return Json::Object{
        {job_id_member, job_id},
        {directory_member, job.request.directory().to_string()},
        {interval_member, Seconds(_interval_of(job)).count()},
        {status_member, Json(_name_of(progress.status))},
        {error_member, progress.error ? Json(*progress.error) : Json()},
        {"checked_at", checked_at ? Converter::unix_seconds(*checked_at) : Json()},
        {bundle_member, latest ? Json(latest->bundle.to_string()) : Json()},
        {"backed_up_at", latest ? Converter::unix_seconds(latest->made_at) : Json()},
        {skipped_member, latest ? static_cast<int64_t>(latest->skipped_count) : 0},
    };
}

string_view Schedule::_name_of(Status status) {
    switch (status) {
        case Status::Waiting: return waiting_status;
        case Status::Running: return running_status;
        case Status::Failed: return failed_status;
    }

    throw logic_error("A backup job has a status with no name");
}

} // namespace backup
