#include "Build.hpp"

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
#include <variant>

#include "BuildRecord.hpp"
#include "bundle/Bundle.hpp"
#include "bundle/DirectoryBuilder.hpp"
#include "bundle/ExpandedBundle.hpp"
#include "bundle/Layers.hpp"
#include "bundle/PartWriter.hpp"
#include "bundle/Protection.hpp"
#include "bundle/Reader.hpp"
#include "bundle/StoredVersion.hpp"
#include "io/IgnoredPaths.hpp"
#include "logger/Logger.hpp"
#include "protocol/BackupMembers.hpp"
#include "protocol/BuildRequest.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"
#include "types/Converter.hpp"
#include "types/Json.hpp"

using backup::Build;
using backup::BuildRecord;
using bundle::Bundle;
using bundle::DirectoryBuilder;
using bundle::ExpandedBundle;
using bundle::Layers;
using bundle::PartWriter;
using bundle::Protection;
using bundle::Reader;
using bundle::StoredVersion;
using io::IgnoredPaths;
using protocol::build_id_member;
using protocol::BuildRequest;
using protocol::bundle_member;
using protocol::directory_member;
using protocol::done_status;
using protocol::error_member;
using protocol::failed_status;
using protocol::finished_at_member;
using protocol::requested_at_member;
using protocol::running_status;
using protocol::skipped_member;
using protocol::status_member;
using protocol::waiting_status;
using std::exception;
using std::holds_alternative;
using std::int64_t;
using std::invalid_argument;
using std::logic_error;
using std::nullopt;
using std::optional;
using std::scoped_lock;
using std::size_t;
using std::string;
using std::string_view;
using std::chrono::system_clock;
using std::filesystem::path;
using storage::IDataSource;
using storage::Identifier;
using types::Converter;
using types::Json;

namespace {

using Password = optional<string_view>;

struct Built {
    Identifier bundle;
    optional<Identifier> previous;
    size_t skipped_count = 0;
};

// The bundle a record names.
struct Earlier {
    ExpandedBundle bundle;
    // Whether a new version would be protected as it is: both plain, or both
    // with one password.
    bool is_protected_alike = false;
};

// Whether password opens the bundle name names, which is protected.
bool is_opened_by(const Reader& reader, const Reader::Name& name, string_view password) {
    string reason = "it is not held";

    try {
        if (reader.read_stored(name, Protection::Credentials{"", password})) {
            return true;
        }
    } catch (const invalid_argument& error) {
        reason = error.what();
    }

    lInfo << "The build is stored whole, since" << Reader::identifier_of(name).to_string()
          << "cannot be opened with the password given:" << reason;
    return false;
}

// The bundle name names, or none, once logged, when it cannot be read.
optional<Earlier> read_back(const Reader& reader, const Reader::Name& name,
                            const Password& password) {
    string reason = "it, or a bundle it extends, is not held";

    try {
        const auto unopened = reader.read_stored(name);
        const auto is_protected =
            unopened && holds_alternative<Bundle::PasswordProtected>(unopened->contents());

        if (is_protected && !password) {
            throw invalid_argument("it is protected, and no password was given");
        }

        auto found = ExpandedBundle::read(
            reader, name,
            password ? optional(Protection::Credentials{"", *password}) : nullopt);

        if (found) {
            return Earlier{*std::move(found), is_protected == password.has_value()};
        }
    } catch (const invalid_argument& error) {
        reason = error.what();
    }

    lInfo << "Every file is read, since" << Reader::identifier_of(name).to_string()
          << "cannot be built from:" << reason;
    return nullopt;
}

// The bundle record names, as it keeps it or else read back.
optional<Earlier> earlier_of(const BuildRecord& record, const Reader& reader,
                             const Password& password) {
    const auto& expanded = record.expanded();

    if (!expanded) {
        return read_back(reader, record.name(), password);
    }

    if (record.is_protected() && password) {
        return Earlier{*expanded, is_opened_by(reader, record.name(), *password)};
    }

    return Earlier{*expanded, !record.is_protected() && !password};
}

// Records bundle in file, unless something that is not a record was put there
// since it was read, for which it throws BuildRecord::Unreadable.
void save_record(const path& file, ExpandedBundle bundle, bool is_protected) {
    (void)BuildRecord::load(file);
    BuildRecord(std::move(bundle), is_protected).save(file);
}

// Stores entries as the next version of previous, when there is one: as a
// layer over earlier, where that is protected alike, and otherwise whole.
StoredVersion store_version(Bundle::Entries entries, const optional<Identifier>& previous,
                            const optional<Earlier>& earlier, const PartWriter& writer,
                            size_t max_layers, const Password& password) {
    Bundle::Directory directory;

    directory.entries = std::move(entries);

    if (previous) {
        directory.versions = {previous->to_string()};
    }

    return StoredVersion::store(
        directory, earlier && earlier->is_protected_alike ? optional(earlier->bundle) : nullopt,
        writer, max_layers, password);
}

// Warns of each path of folder that its build leaves out.
void log_left_out(const DirectoryBuilder::ReasonsByPath& skipped, const string& folder) {
    for (const auto& [path, reason] : skipped) {
        lWarn << "Left" << path << "out of the build of" << folder + ":" << reason;
    }
}

// The folder request names, built, stored, and recorded. Throws what looking
// at the folder, the store, or the record does.
Built build_folder(const BuildRequest& request, const IDataSource::Ptr& store,
                   const Build::Settings& settings) {
    const auto& folder = request.directory().to_string();
    const auto record_file = BuildRecord::file_beside(folder);

    if (!record_file) {
        throw invalid_argument("Nothing is beside the folder to record its build in");
    }

    const Password password = request.password();
    const Reader reader(store, {settings.max_bundle_bytes});
    const auto record = BuildRecord::load(*record_file);
    const auto earlier = record ? earlier_of(*record, reader, password) : nullopt;
    const PartWriter writer(store, settings.max_object_bytes,
                            password ? PartWriter::PartEncryption::Encrypted
                                     : PartWriter::PartEncryption::Plain);
    const DirectoryBuilder builder(writer, settings.attribute_transfer);
    Bundle::Entries previous;

    if (earlier) {
        previous.insert(earlier->bundle.entries().begin(), earlier->bundle.entries().end());
    }

    auto build = builder.build(folder, IgnoredPaths(settings.ignored), previous);

    log_left_out(build.skipped, folder);

    auto version = Layers::visible(build.entries);
    Built built;

    built.skipped_count = build.skipped.size();

    if (record) {
        built.previous = Reader::identifier_of(record->name());
    }

    if (record && earlier && earlier->is_protected_alike
        && earlier->bundle.changes(version).empty()) {
        built.bundle = *built.previous;

        // So that the next build need not read the bundle back.
        if (!record->expanded()) {
            save_record(*record_file, earlier->bundle, password.has_value());
        }

        return built;
    }

    const auto stored = store_version(std::move(build.entries), built.previous, earlier, writer,
                                      settings.max_layers, password);

    save_record(*record_file, stored.expanded(std::move(version)), password.has_value());
    built.bundle = stored.identifier();
    return built;
}

} // namespace

namespace backup {

Build::Build(BuildRequest request, Time requested_at)
    : m_request(std::move(request))
    , m_requested_at(requested_at) {}

void Build::mark_running() {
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
        finished.previous = std::move(built.previous);
        finished.skipped_count = built.skipped_count;
    } catch (const exception& error) {
        lWarn << "Could not build" << folder + ":" << error.what();
        finished.status = Status::Failed;
        finished.error = error.what();
    }

    finished.finished_at = system_clock::now();
    _set_progress(std::move(finished));
}

Json Build::report() const {
    const scoped_lock lock(m_mutex);
    const auto& [status, error, finished_at, bundle, previous, skipped_count] = m_progress;

    return Json::Object{
        {build_id_member, m_request.build_id()},
        {directory_member, m_request.directory().to_string()},
        {"protected", m_request.password().has_value()},
        {status_member, Json(_name_of(status))},
        {error_member, error ? Json(*error) : Json()},
        {requested_at_member, Converter::unix_seconds(m_requested_at)},
        {finished_at_member, finished_at ? Converter::unix_seconds(*finished_at) : Json()},
        {bundle_member, bundle ? Json(bundle->to_string()) : Json()},
        {"previous", previous ? Json(previous->to_string()) : Json()},
        {skipped_member, static_cast<int64_t>(skipped_count)},
    };
}

string_view Build::_name_of(Status status) {
    switch (status) {
        case Status::Waiting: return waiting_status;
        case Status::Running: return running_status;
        case Status::Done: return done_status;
        case Status::Failed: return failed_status;
    }

    throw logic_error("A build has a status with no name");
}

void Build::_set_progress(Progress progress) {
    const scoped_lock lock(m_mutex);

    m_progress = std::move(progress);
}

} // namespace backup
