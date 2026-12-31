#include "Build.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <utility>

#include "bundle/Bundle.hpp"
#include "bundle/DirectoryBuilder.hpp"
#include "bundle/PartWriter.hpp"
#include "bundle/StoredDirectory.hpp"
#include "io/IgnoredPaths.hpp"
#include "logger/Logger.hpp"
#include "protocol/BuildRequest.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"
#include "types/Json.hpp"

using backup::Build;
using bundle::Bundle;
using bundle::DirectoryBuilder;
using bundle::PartWriter;
using bundle::StoredDirectory;
using io::IgnoredPaths;
using protocol::BuildRequest;
using std::exception;
using std::int64_t;
using std::logic_error;
using std::runtime_error;
using std::scoped_lock;
using std::size_t;
using std::string_view;
using std::chrono::duration;
using std::chrono::microseconds;
using storage::IDataSource;
using storage::Identifier;
using types::Json;

namespace {

struct Built {
    Identifier bundle;
    size_t skipped = 0;
};

// As the Python node gives a time: seconds since 1970, with a fraction. A
// double tells today's microseconds apart, but not its nanoseconds.
Json seconds_of(Build::Clock::time_point when) {
    return duration<double>(std::chrono::floor<microseconds>(when.time_since_epoch())).count();
}

// The folder request names, built and stored. Throws what looking at the
// folder, or the store, does.
Built build_folder(const BuildRequest& request, const IDataSource::Ptr& store,
                   const Build::Settings& settings) {
    if (request.password()) {
        throw runtime_error("Building with a password is not offered yet");
    }

    const auto& folder = request.directory().to_string();
    const PartWriter writer(store, settings.max_object_bytes);
    const DirectoryBuilder builder(writer, settings.recorder);
    auto build = builder.build(folder, IgnoredPaths(settings.ignored));

    for (const auto& [path, reason] : build.skipped) {
        lWarn << "Left" << path << "out of the build of" << folder + ":" << reason;
    }

    Bundle::Directory directory;

    directory.entries = std::move(build.entries);

    Built built;

    built.bundle = StoredDirectory::store(std::move(directory), writer).identifier();
    built.skipped = build.skipped.size();
    return built;
}

} // namespace

namespace backup {

Build::Build(BuildRequest request, Clock::time_point requested_at)
    : m_request(std::move(request))
    , m_requested_at(requested_at) {}

void Build::begin() {
    Progress running;

    running.status = Status::Running;
    _set_progress(std::move(running));
}

void Build::run(const IDataSource::Ptr& store, const Settings& settings) {
    const auto& folder = m_request.directory().to_string();
    Progress finished;

    try {
        auto built = build_folder(m_request, store, settings);

        lInfo << "Built" << folder << "as" << built.bundle.to_string();
        finished.status = Status::Done;
        finished.bundle = std::move(built.bundle);
        finished.skipped = built.skipped;
    } catch (const exception& error) {
        lWarn << "Could not build" << folder + ":" << error.what();
        finished.status = Status::Failed;
        finished.error = error.what();
    }

    finished.finished_at = Clock::now();
    _set_progress(std::move(finished));
}

Json Build::report() const {
    const scoped_lock lock(m_mutex);
    const auto& [status, error, finished_at, bundle, skipped] = m_progress;

    return Json::Object{
        {"build_id", m_request.build_id()},
        {"directory", m_request.directory().to_string()},
        {"protected", m_request.password().has_value()},
        {"status", Json(_name_of(status))},
        {"error", error ? Json(*error) : Json()},
        {"requested_at", seconds_of(m_requested_at)},
        {"finished_at", finished_at ? seconds_of(*finished_at) : Json()},
        {"bundle", bundle ? Json(bundle->to_string()) : Json()},
        // No build starts from the one before it yet.
        {"previous", Json()},
        {"skipped", static_cast<int64_t>(skipped)},
    };
}

string_view Build::_name_of(Status status) {
    switch (status) {
        case Status::Waiting: return "waiting";
        case Status::Running: return "running";
        case Status::Done: return "done";
        case Status::Failed: return "failed";
    }

    throw logic_error("A build has a status with no name");
}

void Build::_set_progress(Progress progress) {
    const scoped_lock lock(m_mutex);

    m_progress = std::move(progress);
}

} // namespace backup
