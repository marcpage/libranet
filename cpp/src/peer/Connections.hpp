#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "Buckets.hpp"
#include "DialPlan.hpp"
#include "FirstContact.hpp"
#include "NodeListPublisher.hpp"
#include "PeerConnection.hpp"
#include "PeerSession.hpp"
#include "SeekFulfiller.hpp"
#include "identity/MessageVerifier.hpp"
#include "identity/NodeIdentity.hpp"
#include "msg/AsyncChannel.hpp"
#include "msg/IMessage.hpp"
#include "msg/Jobs.hpp"
#include "msg/Timer.hpp"
#include "protocol/NodeList.hpp"
#include "protocol/SeekList.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"
#include "types/Constants.hpp"
#include "types/SharedSettings.hpp"

namespace peer {

// Owns the outgoing connections, and keeps up the peer mix (HighLevelDesign
// §4.6). An address asked for is dialed at once, outside the peer mix.
class Connections {
public:
    using Candidate = DialPlan::Candidate;
    using Clock = DialPlan::Clock;
    using Milliseconds = DialPlan::Milliseconds;
    using ClockFunction = DialPlan::ClockFunction;

    // Events: plain structs, but for their conversion to text.
    // NOLINTBEGIN(*-non-private-member-variables-in-classes)

    struct PeersConnected {
        static constexpr auto name = "peers.connected";

        std::vector<storage::Identifier> node_ids;

        explicit operator std::string() const;
    };

    // Asks for endpoint to be dialed, whatever its rest; what came of it is
    // posted as AddressDialed, naming dial_id.
    struct DialRequested {
        static constexpr auto name = "address.dial_requested";

        std::string dial_id;
        std::string endpoint;

        explicit operator std::string() const;
    };

    struct AddressDialed {
        static constexpr auto name = "address.dialed";

        enum class Outcome : std::uint8_t {
            Connected, // A node proved its id there, and joined the peers
            AlreadyConnected,
            ThisNode,
            Unreached, // No node proved its id there
        };

        std::string dial_id;
        Outcome outcome = Outcome::Unreached;
        std::optional<storage::Identifier> node_id = std::nullopt;
        std::string detail; // Why no node was reached

        // As the Python node names it: connected, already_connected,
        // this_node, or unreached.
        [[nodiscard]] std::string_view outcome_name() const;
        explicit operator std::string() const;
    };

    // NOLINTEND(*-non-private-member-variables-in-classes)

    // From --seed or peers.seed_file.
    struct Seed {
        std::string endpoint;
        std::optional<storage::Identifier> node_id = std::nullopt;
    };

    // How often it looks for closed connections, and nodes whose rest is over.
    static constexpr Milliseconds default_check_interval_ms = types::default_check_interval_ms;

    struct Settings {
        Buckets::ExpectedSizes sizes;
        DialPlan::Rests rests;
        PeerConnection::Limits limits;
        std::vector<Seed> seeds;
        Milliseconds check_interval_ms = default_check_interval_ms;
        SeekFulfiller::Settings fulfiller;
        std::size_t max_decompressed_content_bytes = types::max_decompressed_content_size;
    };

    // identity must outlive it. Peers are given what store holds. A peer's key
    // that is not held is put in key_store, which must be the one verifier
    // reads keys from. Throws std::invalid_argument for a setting it cannot
    // use.
    Connections(const identity::NodeIdentity& identity,
                const std::vector<std::string>& own_endpoints,
                const storage::IDataSource::Ptr& store,
                const storage::IDataSource::Ptr& key_store, identity::MessageVerifier verifier,
                Settings settings, ClockFunction clock = &Clock::now);
    // Closes every connection, as close() does, and waits for each dial under
    // way, which ends within the connect timeout.
    ~Connections();

    // Any thread may call these.

    // Closes every connection, failing the requests waiting on each, and makes
    // no more. A dial asked for after it is answered at once, as Unreached.
    void close();
    [[nodiscard]] std::vector<std::shared_ptr<PeerSession>> open_sessions() const;
    [[nodiscard]] std::vector<storage::Identifier> connected_ids() const;

    // Its threads hold this object, so it is neither copied nor moved.
    Connections(const Connections&) = delete;
    Connections& operator=(const Connections&) = delete;
    Connections(Connections&&) = delete;
    Connections& operator=(Connections&&) = delete;

private:
    struct Peer {
        std::shared_ptr<PeerSession> session;
        std::string endpoint;
    };

    static constexpr auto check_due = "peers.check_due";

    Milliseconds m_check_interval_ms;
    storage::Identifier m_own_id;
    std::shared_ptr<SeekFulfiller> m_fulfiller; // Also first contact's
    FirstContact m_first_contact;
    NodeListPublisher m_node_list_publisher;
    PeerConnection::Limits m_limits;
    std::vector<Seed> m_seeds;
    Milliseconds m_seed_rest_ms;
    ClockFunction m_clock;

    mutable std::mutex m_mutex;
    DialPlan m_dial_plan;                                     // Guarded by m_mutex
    std::optional<std::vector<Candidate>> m_candidates;       // Guarded: none until the first
    protocol::NodeList m_own_list;                            // Guarded: posted at first contact
    protocol::SeekList m_own_seek_list;                       // Guarded: asked at first contact
    std::map<std::string, Peer> m_peers;                      // Guarded: by node id
    std::vector<std::weak_ptr<PeerConnection>> m_to_close;    // Guarded: some may be gone
    std::map<std::string, storage::Identifier> m_dialing;     // Guarded: by node id
    std::set<std::string> m_seeds_dialing;                    // Guarded: by endpoint
    std::map<std::string, Clock::time_point> m_seeds_resting; // Guarded: until, by endpoint
    bool m_refreshing_seek_lists = false;                     // Guarded by m_mutex
    bool m_stopping = false;                                  // Guarded by m_mutex
    msg::Jobs m_jobs;                                         // Dials, posts, reads

    // Made last, and so stopped first.
    msg::AsyncChannel m_channel;
    msg::Timer m_timer;

    [[nodiscard]] bool _is_stopping() const;
    void _keep_to_close(const std::shared_ptr<PeerConnection>& connection);
    void _handle(const msg::IMessage::Ptr& message);
    void _publish_nodes(const protocol::NodeList& nodes, const protocol::NodeList& added);
    void _check_closed();
    void _refresh_seek_lists();
    void _dial_planned();
    void _dial_seeds();
    void _dial(const Candidate& candidate);
    void _dial_seed(const Seed& seed);
    void _answer_or_dial(const DialRequested& request);
    void _dial_requested(const DialRequested& request);
    [[nodiscard]] FirstContact::Contact _make_first_contact(const std::string& endpoint);
    [[nodiscard]] bool _try_endpoint(const std::string& endpoint,
                                     const std::optional<storage::Identifier>& expected);
    [[nodiscard]] AddressDialed::Outcome _add_peer(const std::shared_ptr<PeerSession>& session,
                                                   const std::string& endpoint);
    void _post_connected() const;
    [[nodiscard]] std::vector<std::shared_ptr<PeerSession>> _open_sessions() const;
};

} // namespace peer
