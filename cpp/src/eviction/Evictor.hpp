#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "msg/AsyncChannel.hpp"
#include "msg/IMessage.hpp"
#include "msg/Jobs.hpp"
#include "msg/Timer.hpp"
#include "storage/DataStored.hpp"
#include "storage/Departures.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"
#include "types/Constants.hpp"

namespace eviction {

// Keeps the node within its storage limits (HighLevelDesign §4.5), handing
// content off to peers before deleting it. What is shunned it deletes at once
// (§4.11).
class Evictor {
public:
    using Clock = std::chrono::steady_clock;
    using Milliseconds = std::chrono::milliseconds;
    using ClockFunction = std::function<Clock::time_point()>;
    // The bytes free where content is kept, as far as this node may use them.
    using FreeSpace = std::function<std::uintmax_t()>;

    // Called from its threads, several at once. hand_off() gives the node id
    // of the peer that took the object, if one did.
    struct Peers {
        std::function<std::optional<storage::Identifier>(const storage::Identifier&)> hand_off;
        std::function<std::vector<storage::Identifier>()> connected;
    };

    struct Held {
        storage::Identifier identifier;
        std::size_t size = 0;
    };

    // Events: plain structs, but for their conversion to text.
    // NOLINTBEGIN(*-non-private-member-variables-in-classes)

    struct CandidatesRequested {
        static constexpr auto name = "eviction.candidates_requested";

        std::uintmax_t bytes = 0;
        std::vector<storage::Identifier> exclude;

        explicit operator std::string() const;
    };

    struct Candidates {
        static constexpr auto name = "eviction.candidates";

        std::vector<Held> objects;

        explicit operator std::string() const;
    };

    struct HandedOff {
        static constexpr auto name = "eviction.handed_off";

        Held held;
        std::optional<storage::Identifier> holder;

        explicit operator std::string() const;
    };

    // NOLINTEND(*-non-private-member-variables-in-classes)

    struct Settings {
        // As the Python node's are.
        static constexpr std::uintmax_t default_min_free_bytes = 1 * types::Gigabyte;
        static constexpr std::size_t default_max_hand_offs = 8;
        static constexpr Milliseconds default_stored_grace_ms{30'000};
        static constexpr Milliseconds default_candidates_timeout_ms{60'000};
        // The Python node has no such setting.
        static constexpr Milliseconds default_check_interval_ms{30'000};

        // None for no limit.
        std::optional<std::uintmax_t> max_storage_bytes = std::nullopt;
        // 0 for no limit.
        std::uintmax_t min_free_bytes = default_min_free_bytes;
        std::size_t max_hand_offs = default_max_hand_offs;
        Milliseconds stored_grace_ms = default_stored_grace_ms;
        // How long a request for a list goes unanswered before it is asked
        // again.
        Milliseconds candidates_timeout_ms = default_candidates_timeout_ms;
        // How often the limits are checked, whether or not anything is stored.
        Milliseconds check_interval_ms = default_check_interval_ms;
    };

    // Read each time it is called. Throws std::filesystem::filesystem_error
    // when they cannot be read.
    [[nodiscard]] static FreeSpace free_space_in(std::filesystem::path directory);

    // departures is to include what it hands off, for as long as it may delete
    // it. Posts storage::StorageFull, and again whenever that changes. Throws
    // std::invalid_argument for a setting it cannot use, no store or
    // departures, or a function missing, and what free_space throws.
    Evictor(storage::Identifier own_id, storage::IDataSource::Ptr store,
            storage::Departures::Ptr departures, Peers peers, FreeSpace free_space,
            Settings settings, ClockFunction clock = &Clock::now);
    // Waits for each hand-off under way, which ends within the peers' request
    // timeouts.
    ~Evictor();

    // Its thread holds this object, so it is neither copied nor moved.
    Evictor(const Evictor&) = delete;
    Evictor& operator=(const Evictor&) = delete;
    Evictor(Evictor&&) = delete;
    Evictor& operator=(Evictor&&) = delete;

private:
    using Departure = std::unique_ptr<storage::Departures::Departure>;
    using Identifiers = std::vector<storage::Identifier>;

    static constexpr auto check_due = "eviction.check_due";

    storage::Identifier m_own_id;
    storage::IDataSource::Ptr m_store;
    storage::Departures::Ptr m_departures;
    Peers m_peers;
    FreeSpace m_free_space;
    Settings m_settings;
    ClockFunction m_clock;

    // Used only by the thread.
    // Mistaken: cppcheck loses the constructor in files `using` the class.
    // cppcheck-suppress uninitMemberVarPrivate
    std::uintmax_t m_held_bytes; // Counted where limited
    // As above.
    // cppcheck-suppress uninitMemberVarPrivate
    bool m_full;                                            // As last posted
    std::map<std::string, Clock::time_point> m_stored_at;   // Within the grace
    std::map<std::string, Held> m_handing_off;              // By identifier
    std::map<std::string, Departure> m_departing;           // As m_handing_off
    std::deque<Held> m_candidates;                          // The list, as left
    std::optional<Clock::time_point> m_candidates_asked_at; // While asking
    std::set<std::string> m_shunned;                        // Deleted while asking
    bool m_may_ask_candidates = false;                      // Since the last ask
    bool m_hand_offs_held_off = false;                      // Until the next check
    bool m_warned_over_limits = false;                      // Until back within them
    msg::Jobs m_jobs;                                       // The hand-offs

    // Made last, and so stopped first.
    msg::AsyncChannel m_channel;
    msg::Timer m_timer;

    void _handle(const msg::IMessage::Ptr& message);
    void _handle_stored(const storage::DataStored& stored);
    void _handle_shunned(const storage::Identifier& identifier);
    void _check();
    void _take_candidates(const Candidates& candidates);
    void _handle_handed_off(const HandedOff& handed_off);
    void _note_back_within_limits();
    void _note_full();
    void _evict();
    void _ask_candidates(std::uintmax_t bytes, const Identifiers& kept);
    void _hand_off(const Held& held);
    void _delete(const Held& held, const storage::Identifier& holder);
    void _forget(const Held& held);
};

} // namespace eviction
