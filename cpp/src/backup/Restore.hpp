#pragma once

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "DirectoryWriter.hpp"
#include "bundle/AttributeTransfer.hpp"
#include "bundle/EntryPath.hpp"
#include "bundle/ExpandedBundle.hpp"
#include "bundle/Layers.hpp"
#include "identity/BackupSecret.hpp"
#include "protocol/RestoreRequest.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"
#include "types/Constants.hpp"
#include "types/Json.hpp"

namespace backup {

// A bundle being restored into a folder, as a request asked
// (BackupSpecification §5), in passes, since the store may lack some of it.
// Each pass restores all that it can. One thread may run it while others call
// anything else.
class Restore {
public:
    // What its waiting is timed by. What it reports is in the system's time.
    using Clock = std::chrono::steady_clock;
    using Time = std::chrono::system_clock::time_point;
    using Milliseconds = std::chrono::milliseconds;
    using Identifiers = storage::IDataSource::Identifiers;

    // How long it waits for what the store lacks.
    struct Pace {
        // The Python node's defaults.
        static constexpr Milliseconds default_give_up_after_ms = std::chrono::hours(24);
        static constexpr Milliseconds default_resume_after_ms = std::chrono::seconds(10);

        // Between asking for all of it and asking again.
        Milliseconds ask_interval_ms{};
        // With none of it arriving, before it gives up.
        Milliseconds give_up_after_ms = default_give_up_after_ms;
        // After some of it arrives, for more to, before the next pass.
        Milliseconds resume_after_ms = default_resume_after_ms;
    };

    struct Settings {
        // Of the bundle, and of each extension, once decompressed.
        std::size_t max_bundle_bytes = types::max_decompressed_content_size;
        bundle::AttributeTransfer attribute_transfer;
        // Never written in.
        std::vector<std::filesystem::path> ignored;
    };

    // Its first pass is due now.
    Restore(protocol::RestoreRequest request, Time requested_at, Pace pace,
            Clock::time_point now);

    // Has it reported as running, before it is run.
    void mark_running();
    // Makes a pass, and returns what is now to be asked for. secret is read
    // only for a bundle that is protected. An entry that cannot be restored is
    // logged and left out. What fails is logged and reported, not thrown.
    [[nodiscard]] Identifiers run(const storage::IDataSource::Ptr& store,
                                  identity::BackupSecret& secret, const Settings& settings,
                                  Clock::time_point now);

    // Ends the pass under way, and any later one, as failed: at the next part of
    // a file, without putting that file in place, writing another entry, or
    // logging any as left out.
    void stop() noexcept;

    // Has it carry on at once, as request now asks, asking for all it lacks.
    // False, with nothing changed, unless it is under way or gave up waiting,
    // as it can then only be started over, as another.
    [[nodiscard]] bool ask_again(const protocol::RestoreRequest& request, Clock::time_point now);
    // Tells it that the store now holds identifier. Whether it waited for it.
    bool note_arrival(const storage::Identifier& identifier, Clock::time_point now);
    // When its next pass is due. None while it runs, and once it is done or has
    // failed.
    [[nodiscard]] std::optional<Clock::time_point> due_at() const;

    // As GET /config/api/restores serves it.
    [[nodiscard]] types::Json report() const;

    ~Restore() = default;

    // A mutex is neither copied nor moved.
    Restore(const Restore&) = delete;
    Restore& operator=(const Restore&) = delete;
    Restore(Restore&&) = delete;
    Restore& operator=(Restore&&) = delete;

private:
    enum class Status : std::uint8_t {
        Waiting,
        Running,
        Done,
        Failed,
        GaveUp,
    };

    using Entries = bundle::Layers::Entries;
    using MissingObjects = std::set<storage::Identifier>;

    Time m_requested_at;
    Pace m_pace;
    std::atomic<std::size_t> m_restored_count{0};
    std::atomic<std::size_t> m_skipped_count{0};
    std::atomic<bool> m_stopped{false};

    // Used only by the thread that runs it.
    bool m_has_written = false;
    bool m_has_read_bundle = false;
    // The entries neither restored nor left out, once the bundle is read.
    Entries m_pending;
    // The bundle, to be recorded beside the folder. None unless read and plain.
    std::optional<bundle::ExpandedBundle> m_expanded;
    // What each entry the last pass could not restore lacked.
    std::map<bundle::EntryPath, Identifiers> m_missing_by_entry;

    mutable std::mutex m_mutex;
    // The rest is guarded by m_mutex.
    // Mistaken: cppcheck loses the constructor in files `using` the class.
    // cppcheck-suppress uninitMemberVarPrivate
    protocol::RestoreRequest m_request;
    Status m_status = Status::Waiting;
    std::optional<std::string> m_error;
    std::optional<Time> m_finished_at;
    MissingObjects m_missing;
    Clock::time_point m_due_at;
    // When any of what it lacks last arrived, or it was last asked for.
    Clock::time_point m_waiting_since;
    // When it last asked for all it lacks.
    std::optional<Clock::time_point> m_asked_at;

    [[nodiscard]] static std::string_view _name_of(Status status);

    // Throws once stopped.
    void _check_running() const;
    [[nodiscard]] protocol::RestoreRequest _request_copy() const;
    [[nodiscard]] MissingObjects _restore_available(const storage::IDataSource::Ptr& store,
                                                    identity::BackupSecret& secret,
                                                    const Settings& settings);
    [[nodiscard]] Identifiers _read_bundle(const protocol::RestoreRequest& request,
                                           const storage::IDataSource::Ptr& store,
                                           identity::BackupSecret& secret,
                                           std::size_t max_bundle_bytes);
    void _plan(const Entries& entries, const std::string& folder);
    void _place_all(DirectoryWriter& writer, const std::string& folder);
    void _place(DirectoryWriter& writer, Entries::const_iterator entry,
                const std::string& folder);
    void _leave_out(const bundle::EntryPath& item, const std::string& folder,
                    std::string_view reason);

    [[nodiscard]] Identifiers _wait_for(const MissingObjects& missing, Clock::time_point now);
    void _hurry_if_any_held(const MissingObjects& missing, const storage::IDataSource& store,
                            Clock::time_point now);
    void _finish(Status status, std::optional<std::string> error);
    void _log_outcome() const;
};

} // namespace backup
