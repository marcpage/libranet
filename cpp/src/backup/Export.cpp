#include "Export.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "bundle/NeededObjects.hpp"
#include "bundle/Protection.hpp"
#include "io/IgnoredPaths.hpp"
#include "logger/Logger.hpp"
#include "msg/Channel.hpp"
#include "protocol/BackupMembers.hpp"
#include "protocol/ExportRequest.hpp"
#include "protocol/OnConflict.hpp"
#include "storage/ArchiveWriter.hpp"
#include "storage/DataNotFound.hpp"
#include "storage/IDataSource.hpp"
#include "types/Constants.hpp"
#include "types/Converter.hpp"
#include "types/Json.hpp"

using backup::Export;
using bundle::NeededObjects;
using bundle::Protection;
using io::IgnoredPaths;
using msg::Channel;
using protocol::archive_member;
using protocol::bundle_member;
using protocol::done_status;
using protocol::error_member;
using protocol::export_id_member;
using protocol::ExportRequest;
using protocol::failed_status;
using protocol::finished_at_member;
using protocol::on_conflict_member;
using protocol::OnConflict;
using protocol::requested_at_member;
using protocol::running_status;
using protocol::status_member;
using protocol::waiting_status;
using std::exception;
using std::int64_t;
using std::logic_error;
using std::max;
using std::nullopt;
using std::optional;
using std::runtime_error;
using std::scoped_lock;
using std::size_t;
using std::string;
using std::string_view;
using std::to_string;
using std::chrono::system_clock;
using std::filesystem::exists;
using std::filesystem::path;
using std::filesystem::symlink_status;
using storage::ArchiveWriter;
using storage::DataNotFound;
using storage::IDataSource;
using types::Converter;
using types::Json;
using types::max_decompressed_content_size;

namespace {

// How many objects were written, or else what the store lacks.
struct Outcome {
    size_t object_count = 0;
    IDataSource::Identifiers missing;
};

optional<Protection::Credentials> credentials_in(const ExportRequest& request) {
    const auto& password = request.password();

    return password ? optional(Protection::Credentials{"", *password}) : nullopt;
}

// Writes what request asks for from what store holds.
Outcome write_archive(const ExportRequest& request, const IDataSource::Ptr& store,
                      const Export::Settings& settings) {
    const path archive(request.archive().to_string());

    IgnoredPaths(settings.ignored).check_not_ignored(archive);

    // Not followed, so that a symlink that leads nowhere is not replaced.
    if (OnConflict::Behavior::Refuse == request.on_conflict()
        && exists(symlink_status(archive))) {
        throw runtime_error("Already there, and the export may not overwrite it: "
                            + archive.string());
    }

    const auto needed = NeededObjects::of(request.bundle(), store, settings.max_bundle_bytes,
                                          credentials_in(request));

    if (!needed.missing().empty()) {
        return {0, needed.missing()};
    }

    // A bundle may be let be larger than other content.
    const auto limit = max(settings.max_bundle_bytes, max_decompressed_content_size);
    ArchiveWriter writer(archive);

    for (const auto& identifier : needed.identifiers()) {
        const auto body = store->get(identifier);

        if (!body) {
            return {0, {identifier}};
        }

        // Checked, since a node trusts what an archive it is given holds.
        if (!identifier.content_of(*body, limit)) {
            throw runtime_error("What is stored does not match its id, "
                                + identifier.to_string());
        }

        (void)writer.put(identifier, *body);
    }

    writer.commit();
    return {needed.identifiers().size(), {}};
}

} // namespace

namespace backup {

Export::Export(ExportRequest request, Time requested_at)
    : m_request(std::move(request))
    , m_requested_at(requested_at) {}

void Export::mark_running() {
    Progress running;

    running.status = Status::Running;
    _set_progress(std::move(running));
}

void Export::run(const IDataSource::Ptr& store, const Settings& settings) {
    const auto bundle = m_request.bundle().to_string();
    const auto& archive = m_request.archive().to_string();
    Progress finished;

    try {
        const auto [object_count, missing] = write_archive(m_request, store, settings);

        if (!missing.empty()) {
            for (const auto& identifier : missing) {
                Channel::post(DataNotFound{identifier});
            }

            throw runtime_error("Lacks " + to_string(missing.size())
                                + " of the objects it needs");
        }

        lInfo << "Exported " + bundle + " to " + archive + ", objects:" << object_count;
        finished.status = Status::Done;
        finished.object_count = object_count;
    } catch (const exception& error) {
        lWarn << "Could not export " + bundle + " to " + archive + ":" << error.what();
        finished.status = Status::Failed;
        finished.error = error.what();
    }

    finished.finished_at = system_clock::now();
    _set_progress(std::move(finished));
}

Json Export::report() const {
    const scoped_lock lock(m_mutex);
    const auto& [status, error, finished_at, object_count] = m_progress;

    return Json::Object{
        {export_id_member, m_request.export_id()},
        {bundle_member, m_request.bundle().to_string()},
        {archive_member, m_request.archive().to_string()},
        {on_conflict_member, OnConflict::to_string(m_request.on_conflict())},
        {status_member, Json(_name_of(status))},
        {error_member, error ? Json(*error) : Json()},
        {requested_at_member, Converter::unix_seconds(m_requested_at)},
        {finished_at_member, finished_at ? Converter::unix_seconds(*finished_at) : Json()},
        {"objects", static_cast<int64_t>(object_count)},
    };
}

string_view Export::_name_of(Status status) {
    switch (status) {
        case Status::Waiting: return waiting_status;
        case Status::Running: return running_status;
        case Status::Done: return done_status;
        case Status::Failed: return failed_status;
    }

    throw logic_error("An export has a status with no name");
}

void Export::_set_progress(Progress progress) {
    const scoped_lock lock(m_mutex);

    m_progress = std::move(progress);
}

} // namespace backup
