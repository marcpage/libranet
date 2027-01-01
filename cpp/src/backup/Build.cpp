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
#include "bundle/Layers.hpp"
#include "bundle/PartWriter.hpp"
#include "bundle/Protection.hpp"
#include "bundle/Reader.hpp"
#include "bundle/StoredVersion.hpp"
#include "bundle/Superseded.hpp"
#include "io/IgnoredPaths.hpp"
#include "logger/Logger.hpp"
#include "protocol/BuildRequest.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"
#include "types/Json.hpp"

using backup::Build;
using backup::BuildRecord;
using bundle::Bundle;
using bundle::DirectoryBuilder;
using bundle::Layers;
using bundle::PartWriter;
using bundle::Protection;
using bundle::Reader;
using bundle::StoredVersion;
using bundle::Superseded;
using io::IgnoredPaths;
using protocol::BuildRequest;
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
using std::chrono::duration;
using std::chrono::microseconds;
using std::filesystem::path;
using storage::IDataSource;
using storage::Identifier;
using types::Json;

namespace {

using Password = optional<string_view>;

struct Built {
    Identifier bundle;
    optional<Identifier> previous;
    size_t skipped = 0;
};

// The bundle a record names.
struct Earlier {
    Superseded bundle;
    // Whether a new version would be protected as it is: both plain, or both
    // with one password.
    bool is_alike = false;
};

// As the Python node gives a time: seconds since 1970, with a fraction. A
// double tells today's microseconds apart, but not its nanoseconds.
Json seconds_of(Build::Clock::time_point when) {
    return duration<double>(std::chrono::floor<microseconds>(when.time_since_epoch())).count();
}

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

        auto found = Superseded::read(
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

// Those of a build, which hides no path.
Layers::Entries visible_entries(const Bundle::Entries& entries) {
    Layers::Entries visible;

    for (const auto& [path, entry] : entries) {
        if (entry) {
            visible.emplace_hint(visible.end(), path, *entry);
        }
    }

    return visible;
}

// Records bundle in file, unless something that is not a record was put there
// since it was read, for which it throws BuildRecord::Unusable.
void save_record(const path& file, Superseded bundle, bool is_protected) {
    (void)BuildRecord::load(file);
    BuildRecord(std::move(bundle), is_protected).save(file);
}

// The folder request names, built, stored, and recorded. Throws what looking
// at the folder, the store, or the record does.
Built build_folder(const BuildRequest& request, const IDataSource::Ptr& store,
                   const Build::Settings& settings) {
    const auto& folder = request.directory().to_string();
    const auto record_file = BuildRecord::beside(folder);

    if (!record_file) {
        throw invalid_argument("Nothing is beside the folder to record its build in");
    }

    const Password password = request.password();
    const Reader reader(store, {settings.max_bundle_bytes});
    const auto record = BuildRecord::load(*record_file);
    const auto earlier = record ? earlier_of(*record, reader, password) : nullopt;
    const PartWriter writer(store, settings.max_object_bytes,
                            password ? PartWriter::Parts::Encrypted : PartWriter::Parts::Plain);
    const DirectoryBuilder builder(writer, settings.recorder);
    Bundle::Entries previous;

    if (earlier) {
        previous.insert(earlier->bundle.entries().begin(), earlier->bundle.entries().end());
    }

    auto build = builder.build(folder, IgnoredPaths(settings.ignored), previous);

    for (const auto& [path, reason] : build.skipped) {
        lWarn << "Left" << path << "out of the build of" << folder + ":" << reason;
    }

    auto version = visible_entries(build.entries);
    Built built;

    built.skipped = build.skipped.size();

    if (record) {
        built.previous = Reader::identifier_of(record->name());
    }

    if (record && earlier && earlier->is_alike && earlier->bundle.changes(version).empty()) {
        built.bundle = *built.previous;

        // So that the next build need not read the bundle back.
        if (!record->expanded()) {
            save_record(*record_file, earlier->bundle, password.has_value());
        }

        return built;
    }

    Bundle::Directory directory;

    directory.entries = std::move(build.entries);

    if (built.previous) {
        directory.versions = {built.previous->to_string()};
    }

    const auto stored = StoredVersion::store(
        directory, earlier && earlier->is_alike ? optional(earlier->bundle) : nullopt, writer,
        settings.max_layers, password);

    save_record(*record_file, stored.expanded(std::move(version)), password.has_value());
    built.bundle = stored.identifier();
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
        finished.previous = std::move(built.previous);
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
    const auto& [status, error, finished_at, bundle, previous, skipped] = m_progress;

    return Json::Object{
        {"build_id", m_request.build_id()},
        {"directory", m_request.directory().to_string()},
        {"protected", m_request.password().has_value()},
        {"status", Json(_name_of(status))},
        {"error", error ? Json(*error) : Json()},
        {"requested_at", seconds_of(m_requested_at)},
        {"finished_at", finished_at ? seconds_of(*finished_at) : Json()},
        {"bundle", bundle ? Json(bundle->to_string()) : Json()},
        {"previous", previous ? Json(previous->to_string()) : Json()},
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
