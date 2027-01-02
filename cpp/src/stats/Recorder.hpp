#pragma once

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "ContentUses.hpp"
#include "NodeAddresses.hpp"
#include "Sought.hpp"
#include "db/Batch.hpp"
#include "db/Database.hpp"
#include "eviction/Scorer.hpp"
#include "msg/AsyncChannel.hpp"
#include "msg/IMessage.hpp"
#include "msg/Timer.hpp"
#include "protocol/NodeList.hpp"
#include "protocol/SeekList.hpp"
#include "storage/HashPrefix.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"

namespace stats {

// What the node remembers of the network and of how content is used, in a
// database only this opens.
class Recorder {
public:
    using Clock = NodeAddresses::Clock;
    using Milliseconds = std::chrono::milliseconds;
    using ClockFunction = NodeAddresses::ClockFunction;
    using Source = NodeAddresses::Source;

    // Events: plain structs, but for their conversion to text.
    // NOLINTBEGIN(*-non-private-member-variables-in-classes)

    // How each endpoint was learned; one sources does not name was relayed.
    struct NodesReceived {
        static constexpr auto name = "nodes.received";

        protocol::NodeList nodes;
        std::map<std::string, Source> sources;

        explicit operator std::string() const;
    };

    struct ConnectionOpened {
        static constexpr auto name = "connection.opened";

        storage::Identifier node_id;
        std::string endpoint;

        explicit operator std::string() const;
    };

    // Nothing answered, or some other node did.
    struct ConnectionFailed {
        static constexpr auto name = "connection.failed";

        storage::Identifier node_id;
        std::string endpoint;

        explicit operator std::string() const;
    };

    // added names the entries the list posted before did not.
    struct NodesUpdated {
        static constexpr auto name = "nodes.updated";

        protocol::NodeList nodes;
        protocol::NodeList added;

        explicit operator std::string() const;
    };

    struct CandidatesUpdated {
        static constexpr auto name = "candidates.updated";

        std::vector<NodeAddresses::Candidate> candidates;

        explicit operator std::string() const;
    };

    // node is the node that asked, if one did, and relays what it said in
    // X-Search-Relays, if usable (HttpApi §6).
    struct SearchRequested {
        static constexpr auto name = "data.search_requested";

        storage::HashPrefix prefix;
        std::optional<storage::Identifier> node = std::nullopt;
        std::size_t relays = 0;

        explicit operator std::string() const;
    };

    struct SeekUpdated {
        static constexpr auto name = "seek.updated";

        protocol::SeekList seek_list;

        explicit operator std::string() const;
    };

    // NOLINTEND(*-non-private-member-variables-in-classes)

    // As the Python node's are.
    static constexpr Milliseconds default_derive_interval_ms{60'000};
    static constexpr std::size_t default_max_candidates = 256;

    struct Settings {
        // stats.derive_interval_seconds. What is recorded is committed as
        // often, so a crash loses as much.
        Milliseconds derive_interval_ms = default_derive_interval_ms;
        NodeAddresses::Limits limits;
        // stats.seek_entry_ttl_seconds.
        Milliseconds seek_entry_ttl_ms = Sought::default_entry_ttl_ms;
        std::size_t max_candidates = default_max_candidates; // storage.max_candidates
        // How what to let go of first is weighed.
        eviction::Scorer::Floors eviction_floors = {};
    };

    // What store holds is compared with the records as this starts, and after
    // records are lost, since a crash, a full disk or a new database leaves
    // them behind it. own_id and own_endpoints are this node's. Throws
    // std::invalid_argument for a setting it cannot use, an own endpoint that
    // is not one, no store, or no clock; and what
    // db::Database::open_or_replace() does when the database cannot be opened.
    // A damaged one is set aside, and a new one started.
    Recorder(storage::IDataSource::Ptr store, const std::filesystem::path& database_path,
             storage::Identifier own_id, std::vector<std::string> own_endpoints, Settings settings,
             ClockFunction clock = &Clock::now);

    // What the database at database_path says is shunned, in no particular
    // order, for before a Recorder is made on it. Opens the database as the
    // constructor does, and closes it. Throws db::SqliteError when it cannot be
    // read.
    [[nodiscard]] static std::vector<storage::Identifier>
    shunned_in(const std::filesystem::path& database_path);

    // Commits what it has recorded. The events it has not are let go.
    ~Recorder() = default;

    // Its thread holds this object, so it is neither copied nor moved.
    Recorder(const Recorder&) = delete;
    Recorder& operator=(const Recorder&) = delete;
    Recorder(Recorder&&) = delete;
    Recorder& operator=(Recorder&&) = delete;

private:
    static constexpr auto derive_due = "stats.derive_due";

    storage::IDataSource::Ptr m_store;
    storage::Identifier m_own_id;
    std::vector<std::string> m_own_endpoints;
    Milliseconds m_derive_interval_ms;
    // Mistaken: cppcheck loses the constructor in files `using` the class.
    // cppcheck-suppress uninitMemberVarPrivate
    std::size_t m_max_candidates;
    eviction::Scorer::Floors m_eviction_floors;
    ClockFunction m_clock;
    db::Database m_database;
    // Mistaken: cppcheck loses NodeAddresses's constructors.
    // cppcheck-suppress uninitMemberVarPrivate
    NodeAddresses m_addresses;
    // Mistaken: cppcheck loses ContentUses's constructors.
    // cppcheck-suppress uninitMemberVarPrivate
    ContentUses m_content_uses;
    // Mistaken: cppcheck loses Sought's constructors.
    // cppcheck-suppress uninitMemberVarPrivate
    Sought m_sought;
    // Destroyed once the thread has stopped, which commits what is left.
    // Mistaken: cppcheck loses Batch's constructor.
    // cppcheck-suppress uninitMemberVarPrivate
    db::Batch m_batch;

    // Used only by the thread.
    bool m_derived = false;
    // The batch's losses() when the store was last compared, if it was.
    std::optional<std::size_t> m_compared_losses;
    std::vector<storage::Identifier> m_shunned; // Not yet committed
    protocol::NodeList m_node_list;
    std::vector<NodeAddresses::Candidate> m_candidates;
    protocol::SeekList m_seek_list;

    // Made last, and so stopped first.
    msg::AsyncChannel m_channel;
    msg::Timer m_timer;

    void _receive(const msg::IMessage::Ptr& message);
    void _commit_shunned();
    void _handle(const msg::IMessage::Ptr& message);
    void _derive();
    void _post_seek_list();
};

} // namespace stats
