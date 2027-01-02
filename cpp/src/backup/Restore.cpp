#include "Restore.hpp"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <iterator>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

#include "BuildRecord.hpp"
#include "DirectoryWriter.hpp"
#include "bundle/Bundle.hpp"
#include "bundle/EntryPath.hpp"
#include "bundle/ExpandedBundle.hpp"
#include "bundle/Layers.hpp"
#include "bundle/PathWalk.hpp"
#include "bundle/Protection.hpp"
#include "bundle/Reader.hpp"
#include "identity/BackupSecret.hpp"
#include "io/IgnoredPaths.hpp"
#include "logger/Logger.hpp"
#include "protocol/BackupMembers.hpp"
#include "protocol/OnConflict.hpp"
#include "protocol/RestoreRequest.hpp"
#include "storage/Arrivals.hpp"
#include "storage/HashPrefix.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"
#include "types/Converter.hpp"
#include "types/Json.hpp"

using backup::BuildRecord;
using backup::DirectoryWriter;
using backup::Restore;
using bundle::Bundle;
using bundle::EntryPath;
using bundle::ExpandedBundle;
using bundle::Layers;
using bundle::PathWalk;
using bundle::Protection;
using bundle::Reader;
using identity::BackupSecret;
using io::IgnoredPaths;
using protocol::bundle_member;
using protocol::directory_member;
using protocol::done_status;
using protocol::error_member;
using protocol::failed_status;
using protocol::finished_at_member;
using protocol::on_conflict_member;
using protocol::OnConflict;
using protocol::requested_at_member;
using protocol::restore_id_member;
using protocol::RestoreRequest;
using protocol::running_status;
using protocol::skipped_member;
using protocol::status_member;
using protocol::waiting_status;
using std::any_of;
using std::atomic;
using std::back_inserter;
using std::count;
using std::errc;
using std::error_code;
using std::exception;
using std::exchange;
using std::get;
using std::get_if;
using std::holds_alternative;
using std::includes;
using std::int64_t;
using std::invalid_argument;
using std::logic_error;
using std::make_shared;
using std::max;
using std::min;
using std::nullopt;
using std::optional;
using std::runtime_error;
using std::scoped_lock;
using std::set;
using std::set_difference;
using std::size_t;
using std::stable_sort;
using std::string;
using std::string_view;
using std::system_error;
using std::to_string;
using std::uintmax_t;
using std::vector;
using std::visit;
using std::chrono::duration_cast;
using std::chrono::seconds;
using std::chrono::system_clock;
using std::filesystem::directory_iterator;
using std::filesystem::path;
using storage::Arrivals;
using storage::HashPrefix;
using storage::IDataSource;
using storage::Identifier;
using types::Converter;
using types::Json;

namespace {

using Entries = Layers::Entries;

template<typename Identifiers>
string comma_separated(const Identifiers& identifiers) {
    string list;

    for (const auto& identifier : identifiers) {
        list += (list.empty() ? "" : ", ") + identifier.to_string();
    }

    return list;
}

// Why a restore that waited give_up_after_ms for missing ends. entry_count is
// how many entries wait, or 0 when the bundle itself cannot be read yet.
string reason_to_give_up(const set<Identifier>& missing, size_t entry_count,
                         Restore::Milliseconds give_up_after_ms) {
    return "Gave up, as none of the content it waits for arrived in "
           + to_string(duration_cast<seconds>(give_up_after_ms).count()) + " seconds; "
           + (0 == entry_count ? "the bundle cannot be read without " + comma_separated(missing)
                               : to_string(entry_count) + " entries lacking "
                                     + to_string(missing.size()) + " objects were not restored");
}

// Warns of each extended attribute that could not be set in folder.
void log_unset_attributes(const DirectoryWriter::UnsetAttributeCounts& counts,
                          const string& folder) {
    for (const auto& [name_and_reason, entries] : counts) {
        lWarn << "Left extended attribute" << name_and_reason.first << "unset on" << entries
              << "entries in" << folder + ":" << name_and_reason.second;
    }
}

// Whether a file or a symlink is where a folder above item would be.
bool is_beneath_another(const Entries& entries, const EntryPath& item) {
    const auto folders = item.folders_above();

    return any_of(folders.begin(), folders.end(), [&entries](const EntryPath& folder) {
        const auto found = entries.find(folder);

        return entries.end() != found
               && !holds_alternative<Bundle::DirectoryMarker>(found->second);
    });
}

// Whether the symlink at link may lead out of the folder. One followed too far
// to tell may, since another platform may follow it further.
bool may_lead_outside(const Entries& entries, const EntryPath& link) {
    const auto reached =
        PathWalk::follow(entries, link.to_string(), PathWalk::Unlisted::Directory);
    const auto* const dead_end = get_if<PathWalk::DeadEnd>(&reached);

    return nullptr != dead_end
           && (PathWalk::DeadEnd::Outside == *dead_end
               || PathWalk::DeadEnd::TooManyLinks == *dead_end
               || PathWalk::DeadEnd::TargetTooLong == *dead_end);
}

// Whether what went wrong writing one entry would go wrong for every other.
bool stops_all(const error_code& error) {
    return ENOSPC == error.value() || EDQUOT == error.value() || EIO == error.value()
           || EROFS == error.value();
}

// Throws unless folder may be written into.
void check_folder(const path& folder, OnConflict::Behavior on_conflict,
                  const IgnoredPaths& ignored) {
    ignored.check_not_ignored(folder);

    if (OnConflict::Behavior::Overwrite == on_conflict) {
        return;
    }

    error_code error;
    const directory_iterator first(folder, error);

    if (errc::no_such_file_or_directory == error) {
        return;
    }

    if (error) {
        throw system_error(error, "Cannot look in " + folder.string());
    }

    if (directory_iterator() != first) {
        throw runtime_error("Not empty, and the restore may not overwrite what is there: "
                            + folder.string());
    }
}

// Ends a pass. It is of no kind thrown for an entry that cannot be restored,
// so that it is never taken for one.
class Stopped : public exception {
public:
    [[nodiscard]] const char* what() const noexcept override {
        return "The restore was stopped";
    }
};

// The store of a pass, which throws Stopped for the next object looked for or
// read once is_stopped.
class StoppableSource final : public IDataSource {
public:
    // is_stopped must outlive this.
    StoppableSource(IDataSource::Ptr store, const atomic<bool>& is_stopped)
        : m_store(std::move(store))
        , m_is_stopped(&is_stopped) {}

    [[nodiscard]] bool has(const Identifier& identifier) const override {
        _check_running();
        return m_store->has(identifier);
    }

    [[nodiscard]] optional<Data> get(const Identifier& identifier) const override {
        _check_running();
        return m_store->get(identifier);
    }

    void put(const Identifier& identifier, const Data& body) const override {
        m_store->put(identifier, body);
    }

    [[nodiscard]] bool remove(const Identifier& identifier) const override {
        return m_store->remove(identifier);
    }

    [[nodiscard]] uintmax_t size() const override {
        return m_store->size();
    }

    [[nodiscard]] vector<Held> held() const override {
        return m_store->held();
    }

    [[nodiscard]] Identifiers starting_with(const HashPrefix& prefix) const override {
        return m_store->starting_with(prefix);
    }

private:
    IDataSource::Ptr m_store;
    const atomic<bool>* m_is_stopped;

    void _check_running() const {
        if (*m_is_stopped) {
            throw Stopped();
        }
    }
};

// Places an entry of any kind, so that a kind added later does not compile
// until how it is placed is told here. Each returns the parts lacked.
class EntryPlacer {
public:
    // Each must outlive this.
    EntryPlacer(DirectoryWriter& writer, const EntryPath& item)
        : m_writer(&writer)
        , m_path(&item) {}

    [[nodiscard]] DirectoryWriter::MissingParts operator()(const Bundle::File& file) const {
        return m_writer->place_file(*m_path, file);
    }

    [[nodiscard]] DirectoryWriter::MissingParts operator()(const Bundle::Symlink& symlink) const {
        m_writer->place_symlink(*m_path, symlink);
        return {};
    }

    [[nodiscard]] DirectoryWriter::MissingParts
    operator()(const Bundle::DirectoryMarker& marker) const {
        return m_writer->place_directory(*m_path, marker.properties);
    }

private:
    DirectoryWriter* m_writer;
    const EntryPath* m_path;
};

} // namespace

namespace backup {

Restore::Restore(RestoreRequest request, Time requested_at, Pace pace,
                 Clock::time_point now)
    : m_requested_at(requested_at)
    , m_pace(pace)
    , m_request(std::move(request))
    , m_due_at(now)
    , m_waiting_since(now) {}

void Restore::mark_running() {
    const scoped_lock lock(m_mutex);

    m_status = Status::Running;
}

Restore::Identifiers Restore::run(const IDataSource::Ptr& store, BackupSecret& secret,
                                  const Settings& settings, Clock::time_point now) {
    Identifiers to_ask_for;

    try {
        const auto missing =
            _restore_available(make_shared<StoppableSource>(store, m_stopped), secret, settings);

        to_ask_for = _wait_for(missing, now);
        _hurry_if_any_held(missing, *store, now);
    } catch (const exception& error) {
        const scoped_lock lock(m_mutex);

        _finish(Status::Failed, error.what());
    }

    _log_outcome();
    return to_ask_for;
}

void Restore::stop() noexcept {
    m_stopped = true;
}

bool Restore::ask_again(const RestoreRequest& request, Clock::time_point now) {
    const scoped_lock lock(m_mutex);

    if (Status::Done == m_status || Status::Failed == m_status) {
        return false;
    }

    if (Status::GaveUp == m_status) {
        m_status = Status::Waiting;
        m_error = nullopt;
        m_finished_at = nullopt;
    }

    m_request = request;
    m_due_at = now;
    m_waiting_since = now;
    m_asked_at = nullopt;
    return true;
}

bool Restore::note_arrival(const Identifier& identifier, Clock::time_point now) {
    const scoped_lock lock(m_mutex);

    if (0 == m_missing.erase(identifier)) {
        return false;
    }

    m_waiting_since = now;
    m_due_at = min(m_due_at, m_missing.empty() ? now : now + m_pace.resume_after_ms);
    return true;
}

optional<Restore::Clock::time_point> Restore::due_at() const {
    const scoped_lock lock(m_mutex);

    return Status::Waiting == m_status ? optional(m_due_at) : nullopt;
}

Json Restore::report() const {
    const scoped_lock lock(m_mutex);

    return Json::Object{
        {restore_id_member, m_request.restore_id()},
        {bundle_member, m_request.bundle().to_string()},
        {directory_member, m_request.directory().to_string()},
        {on_conflict_member, OnConflict::to_string(m_request.on_conflict())},
        {status_member, Json(_name_of(m_status))},
        {error_member, m_error ? Json(*m_error) : Json()},
        {requested_at_member, Converter::unix_seconds(m_requested_at)},
        {finished_at_member, m_finished_at ? Converter::unix_seconds(*m_finished_at) : Json()},
        {"restored", static_cast<int64_t>(m_restored_count)},
        {skipped_member, static_cast<int64_t>(m_skipped_count)},
        {"missing", static_cast<int64_t>(m_missing.size())},
    };
}

string_view Restore::_name_of(Status status) {
    switch (status) {
        case Status::Waiting: return waiting_status;
        case Status::Running: return running_status;
        case Status::Done: return done_status;
        case Status::Failed:
        case Status::GaveUp: return failed_status;
    }

    throw logic_error("A restore has a status with no name");
}

void Restore::_check_running() const {
    if (m_stopped) {
        throw Stopped();
    }
}

RestoreRequest Restore::_request_copy() const {
    const scoped_lock lock(m_mutex);

    return m_request;
}

// Restores what it can, and returns what the store lacks of the rest.
Restore::MissingObjects
Restore::_restore_available(const IDataSource::Ptr& store, BackupSecret& secret,
                            const Settings& settings) {
    _check_running();

    const auto request = _request_copy();
    const path folder(request.directory().to_string());
    const IgnoredPaths ignored(settings.ignored);

    m_missing_by_entry.clear();

    if (!m_has_written) {
        check_folder(folder, request.on_conflict(), ignored);
    }

    if (!m_has_read_bundle) {
        const auto missing = _read_bundle(request, store, secret, settings.max_bundle_bytes);

        if (!missing.empty()) {
            return {missing.begin(), missing.end()};
        }
    }

    const auto record = m_expanded ? BuildRecord::file_beside(folder) : nullopt;

    // Only to throw for what is not a record, before anything is written.
    if (!m_has_written && record) {
        (void)BuildRecord::load(*record);
    }

    // Nothing is waited for, as DirectoryWriter names what it lacks instead.
    Arrivals arrivals;
    DirectoryWriter writer(folder, request.on_conflict(), store, arrivals, ignored,
                           settings.attribute_transfer);

    m_has_written = true;
    _place_all(writer, folder.string());

    log_unset_attributes(writer.unset_attributes(), folder.string());

    MissingObjects missing;

    for (const auto& [item, lacked] : m_missing_by_entry) {
        missing.insert(lacked.begin(), lacked.end());
    }

    if (missing.empty() && record && m_expanded) {
        // Something else may have been put there while it waited.
        (void)BuildRecord::load(*record);
        BuildRecord(*m_expanded, false).save(*record);
    }

    return missing;
}

// Plans what is to be restored, unless the store lacks some of the bundle,
// which is then returned.
Restore::Identifiers Restore::_read_bundle(const RestoreRequest& request,
                                           const IDataSource::Ptr& store,
                                           BackupSecret& secret, size_t max_bundle_bytes) {
    const auto& bundle = request.bundle();
    Reader::Limits limits;

    limits.max_bundle_bytes = max_bundle_bytes;

    Reader reader(store, limits);
    auto result = reader.read(bundle);
    const auto* plain = get_if<Reader::ContentsPtr>(&result);
    const auto is_protected =
        nullptr != plain && holds_alternative<Bundle::PasswordProtected>(**plain);

    if (is_protected) {
        result = reader.read(bundle, Protection::Credentials{"", secret.bytes()});
    }

    if (const auto* const missing = get_if<Reader::Missing>(&result)) {
        return *missing;
    }

    const auto& contents = *get<Reader::ContentsPtr>(result);
    const auto* const entries = get_if<Entries>(&contents);

    if (nullptr == entries) {
        throw invalid_argument("The bundle is not a directory, so it cannot be restored: "
                               + bundle.to_string());
    }

    if (!is_protected) {
        m_expanded = ExpandedBundle::read(reader, bundle);

        // Let go of since it was read.
        if (!m_expanded) {
            return {bundle};
        }
    }

    _plan(*entries, request.directory().to_string());
    return {};
}

void Restore::_plan(const Entries& entries, const string& folder) {
    Entries planned;

    for (const auto& [item, entry] : entries) {
        if (is_beneath_another(entries, item)) {
            _leave_out(item, folder, "It is beneath a file or a symlink of the bundle");
        } else if (holds_alternative<Bundle::Symlink>(entry) && may_lead_outside(entries, item)) {
            _leave_out(item, folder, "It is a symlink that may lead out of the folder");
        } else {
            planned.emplace_hint(planned.end(), item, entry);
        }
    }

    m_pending = std::move(planned);
    m_has_read_bundle = true;
}

// Folders are placed last, deepest first, and each only once nothing beneath
// it is lacking, since writing in one changes its time, and its permissions
// may forbid it.
void Restore::_place_all(DirectoryWriter& writer, const string& folder) {
    vector<Entries::const_iterator> folders;
    set<EntryPath> waiting;

    const auto place = [this, &writer, &folder, &waiting](Entries::const_iterator entry) {
        const auto item = entry->first;

        _place(writer, entry, folder);

        if (m_missing_by_entry.count(item) > 0) {
            const auto above = item.folders_above();

            waiting.insert(above.begin(), above.end());
        }
    };

    for (auto entry = m_pending.cbegin(); m_pending.cend() != entry;) {
        // Found first, as an entry that is placed is no longer pending.
        const auto current = entry++;

        if (holds_alternative<Bundle::DirectoryMarker>(current->second)) {
            folders.push_back(current);
        } else {
            place(current);
        }
    }

    stable_sort(folders.begin(), folders.end(), [](const auto& left, const auto& right) {
        const auto depth_of = [](const auto& entry) {
            const auto& text = entry->first.to_string();

            return count(text.begin(), text.end(), '/');
        };

        return depth_of(left) > depth_of(right);
    });

    for (const auto& entry : folders) {
        if (0 == waiting.count(entry->first)) {
            place(entry);
        }
    }
}

// Once restored or left out, entry is no longer pending. Otherwise, what it
// lacks is noted.
void Restore::_place(DirectoryWriter& writer, Entries::const_iterator entry,
                     const string& folder) {
    const auto& item = entry->first;

    _check_running();

    try {
        auto lacked = visit(EntryPlacer(writer, item), entry->second);

        if (!lacked.empty()) {
            m_missing_by_entry.emplace(item, std::move(lacked));
            return;
        }

        ++m_restored_count;
    } catch (const system_error& error) {
        if (stops_all(error.code())) {
            throw;
        }

        _leave_out(item, folder, error.what());
    } catch (const runtime_error& error) {
        _leave_out(item, folder, error.what());
    } catch (const invalid_argument& error) {
        _leave_out(item, folder, error.what());
    }

    m_pending.erase(entry);
}

void Restore::_leave_out(const EntryPath& item, const string& folder, string_view reason) {
    // Its store may have been stopped with it, and that be the reason.
    _check_running();
    ++m_skipped_count;
    lWarn << "Left" << item.to_string() << "out of" << folder + ":" << reason;
}

// Waits for missing, or is done when there is none, or gives up. Returns what
// is to be asked for: all of it in its time, and otherwise what was not
// before.
Restore::Identifiers Restore::_wait_for(const MissingObjects& missing, Clock::time_point now) {
    const scoped_lock lock(m_mutex);
    const auto waited = exchange(m_missing, missing);

    if (missing.empty()) {
        _finish(Status::Done, nullopt);
        return {};
    }

    // Some of it came without this being told, as it may during a pass.
    if (!includes(missing.begin(), missing.end(), waited.begin(), waited.end())) {
        m_waiting_since = max(m_waiting_since, now);
    }

    const auto give_up_at = m_waiting_since + m_pace.give_up_after_ms;

    if (now >= give_up_at) {
        _finish(Status::GaveUp,
                reason_to_give_up(missing, m_missing_by_entry.size(), m_pace.give_up_after_ms));
        return {};
    }

    Identifiers to_ask_for;

    if (!m_asked_at || now >= *m_asked_at + m_pace.ask_interval_ms) {
        m_asked_at = now;
        to_ask_for.assign(missing.begin(), missing.end());
    } else {
        set_difference(missing.begin(), missing.end(), waited.begin(), waited.end(),
                       back_inserter(to_ask_for));
    }

    m_status = Status::Waiting;
    m_due_at = min(*m_asked_at + m_pace.ask_interval_ms, give_up_at);
    return to_ask_for;
}

// What arrived during the pass, once it was found to be missing, is not told
// of again. The time before giving up is left, in case what the store says it
// has cannot be read.
void Restore::_hurry_if_any_held(const MissingObjects& missing, const IDataSource& store,
                                 Clock::time_point now) {
    if (any_of(missing.begin(), missing.end(),
               [&store](const Identifier& identifier) { return store.has(identifier); })) {
        const scoped_lock lock(m_mutex);

        m_due_at = min(m_due_at, now + m_pace.resume_after_ms);
    }
}

// Called with m_mutex held.
void Restore::_finish(Status status, optional<string> error) {
    m_status = status;
    m_error = std::move(error);
    m_finished_at = system_clock::now();
    m_missing.clear();

    // It is then not carried on, but is kept to be reported.
    if (Status::GaveUp != status) {
        m_pending.clear();
        m_expanded.reset();
    }
}

void Restore::_log_outcome() const {
    const scoped_lock lock(m_mutex);
    const auto folder = m_request.directory().to_string();
    const auto what = m_request.bundle().to_string() + " into " + folder;

    if (Status::GaveUp == m_status) {
        for (const auto& [item, lacked] : m_missing_by_entry) {
            lWarn << "Did not restore" << item.to_string() << "into"
                  << folder + ", lacking" << comma_separated(lacked);
        }
    }

    if (m_error) {
        lWarn << "Could not restore " + what + ":" << *m_error;
    } else if (Status::Done == m_status) {
        lInfo << "Restored" << what;
    } else {
        lInfo << "Restoring" << what << "waits for" << m_missing.size()
              << "objects not held here";
    }
}

} // namespace backup
