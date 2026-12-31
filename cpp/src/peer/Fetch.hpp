#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <variant>
#include <vector>

#include "PeerConnection.hpp"
#include "PeerSession.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"
#include "types/Constants.hpp"
#include "types/ExpiringSet.hpp"
#include "types/SharedSettings.hpp"

namespace peer {

// Searches the connected peers for content the node lacks (HighLevelDesign
// §4.7). Several threads may fetch at once, and each fetch must end before
// this goes.
class Fetch {
public:
    using Clock = std::chrono::steady_clock;
    using Milliseconds = std::chrono::milliseconds;
    using ClockFunction = std::function<Clock::time_point()>;
    using Session = std::shared_ptr<PeerSession>;
    // Called from the threads searching, several at once.
    using Peers = std::function<std::vector<Session>()>;

    enum class Outcome : std::uint8_t {
        Found,     // A peer sent the content, or the node came to hold it
        NotFound,  // The last pass ended without it
        Waiting,   // For its next pass, or slow peers; take_due() says when to go on
        Searching, // A search for it was under way already, and goes on
        HeldOff,   // A search for it found nothing lately
        Stopped,   // stop() ended it, or was called before it began
    };

    struct Settings {
        // As the Python node's are.
        static constexpr std::size_t default_passes = types::default_search_passes;
        static constexpr Milliseconds default_failed_search_hold_ms = std::chrono::minutes(5);
        static constexpr Milliseconds default_retry_after_ms = types::default_retry_after_ms;
        // The Python node has none of these.
        static constexpr Milliseconds default_next_peer_delay_ms = std::chrono::seconds(2);
        static constexpr Milliseconds default_longest_wait_ms = std::chrono::seconds(10);

        std::size_t passes = default_passes;
        Milliseconds failed_search_hold_ms = default_failed_search_hold_ms;
        // How long a peer that gave no Retry-After is left, and the longest a
        // pass waits to begin.
        Milliseconds retry_after_ms = default_retry_after_ms;
        // How long the peers asked may send nothing useful before the next is
        // asked too.
        Milliseconds next_peer_delay_ms = default_next_peer_delay_ms;
        // The longest, from when it is asked, a peer may keep the next from being
        // asked, however fast it sends.
        Milliseconds longest_wait_ms = default_longest_wait_ms;
        // The slowest, on average, a peer may send its answer and be waited for.
        std::size_t min_bytes_per_second =
            PeerConnection::slowest_in_time(PeerConnection::Limits{});
        std::size_t max_decompressed_content_bytes = types::max_decompressed_content_size;
    };

    // Throws std::invalid_argument for a setting it cannot use, no store, or a
    // function missing.
    Fetch(storage::IDataSource::Ptr store, Peers peers, const Settings& settings,
          ClockFunction clock = &Clock::now);

    // Searches for it, unless the node holds it, a search for it is under
    // way, or a new one is held off; or carries on the search take_due() gave
    // it for. Takes no thread while the search waits for its next pass, or for
    // peers that have all taken longer than the next peer delay.
    // Throws what the store throws, and std::bad_alloc if zlib runs out of
    // memory.
    Outcome fetch(const storage::Identifier& identifier);

    // What each search that may go on seeks, the soonest due first.
    // Each is given once, and waits until fetch() is called for it.
    [[nodiscard]] std::vector<storage::Identifier> take_due();

    // As one that found nothing ended lately.
    [[nodiscard]] bool is_held_off(const storage::Identifier& identifier) const;

    // Ends each search under way, and each asked for after.
    void stop();

    ~Fetch() = default;

    // Its searches hold this object.
    Fetch(const Fetch&) = delete;
    Fetch& operator=(const Fetch&) = delete;
    Fetch(Fetch&&) = delete;
    Fetch& operator=(Fetch&&) = delete;

private:
    class Search;
    using SearchPtr = std::shared_ptr<Search>;

    storage::IDataSource::Ptr m_store;
    Peers m_peers;
    Settings m_settings;
    ClockFunction m_clock;
    mutable std::mutex m_mutex;
    bool m_stopped{false};                                 // Guarded by m_mutex
    std::set<std::string> m_searches_under_way;            // Guarded by m_mutex
    std::multimap<Clock::time_point, SearchPtr> m_waiting; // By when due; guarded by m_mutex
    std::map<std::string, SearchPtr> m_due;                // Guarded: take_due() gave them
    types::ExpiringSet<std::string> m_held_off;            // Guarded by m_mutex

    [[nodiscard]] std::variant<Outcome, SearchPtr> _start(const storage::Identifier& identifier);
    [[nodiscard]] Outcome _search(const SearchPtr& search);
    [[nodiscard]] bool _is_stopped() const;
    void _wait(const SearchPtr& search, Clock::time_point until);
    void _hold_off(const storage::Identifier& identifier);
    void _end(const storage::Identifier& identifier);
};

} // namespace peer
