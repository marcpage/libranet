#pragma once

#include <atomic>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "ApplicationsHandler.hpp"
#include "BundleReadHandler.hpp"
#include "BundlesHandler.hpp"
#include "ClientHandler.hpp"
#include "DataHandler.hpp"
#include "NodesHandler.hpp"
#include "SearchHandler.hpp"
#include "SeekHandler.hpp"
#include "SignatureGuard.hpp"
#include "SignedHandler.hpp"
#include "StoreHandler.hpp"
#include "app/Handler.hpp"
#include "app/Registry.hpp"
#include "app/Store.hpp"
#include "bundle/FileReader.hpp"
#include "bundle/Reader.hpp"
#include "identity/MessageSigner.hpp"
#include "identity/MessageVerifier.hpp"
#include "identity/NodeIdentity.hpp"
#include "msg/AsyncChannel.hpp"
#include "net/Address.hpp"
#include "protocol/Body.hpp"
#include "storage/Arrivals.hpp"
#include "storage/IDataSource.hpp"
#include "storage/SearchAnswers.hpp"
#include "types/Constants.hpp"
#include "web/Server.hpp"
#include "web/ServerThread.hpp"

namespace api {

// The node's web server, and its handlers, each behind a SignatureGuard. It
// keeps the lists stats::Recorder posts, so it is made before the recorder.
// cppcheck-suppress noConstructor
class Service {
public:
    using Milliseconds = std::chrono::milliseconds;

    // As the Python node's is.
    static constexpr Milliseconds default_search_cache_ttl_ms{300'000};

    struct Settings {
        // storage.search_min_bits
        std::size_t search_min_bits = storage::SearchAnswers::default_min_bits;
        // storage.max_search_results
        std::size_t max_search_results = storage::SearchAnswers::default_max_identifiers;
        // storage.search_cache_ttl_seconds
        Milliseconds search_cache_ttl_ms = default_search_cache_ttl_ms;
        // Told to a client asking for content the node will look for.
        Milliseconds retry_after_ms = DataHandler::default_retry_after_ms;
        // With no function, the node always looks for content it does not
        // hold.
        DataHandler::IsHeldOff is_held_off = nullptr;
        // With no function, the node takes itself to be handing nothing off.
        DataHandler::IsDeparting is_departing = nullptr;
        identity::MessageVerifier::Window window;
        std::size_t provisional_trust_attempts =
            SignatureGuard::default_provisional_trust_attempts;
        // identity.max_tracked_signers
        std::size_t max_tracked_signers = SignatureGuard::default_max_tracked_signers;
        std::size_t max_decompressed_list_bytes = types::max_decompressed_list_size;
        std::size_t max_decompressed_content_bytes = types::max_decompressed_content_size;
        // storage.max_cached_bundles
        std::size_t max_cached_bundles = bundle::Reader::Limits::default_max_cached_bundles;
        // network.app_wait_seconds: how long a request to read a bundle, a
        // file in one, or signed content, waits for what the store lacks.
        Milliseconds app_wait_ms = bundle::FileReader::Settings::default_part_wait_ms;
        // network.read_ahead_parts
        std::size_t read_ahead_parts = bundle::FileReader::Settings::default_read_ahead_parts;
        // The largest body a request may have.
        std::size_t max_object_bytes = DataHandler::protocol_max_body_bytes;
        // The lists served are each sent in fewer bytes.
        std::size_t max_served_list_bytes = protocol::Body::max_size;
        // storage.max_application_store_bytes
        std::size_t max_application_store_bytes = 1 * types::Megabyte;
        // network.max_bundles_request_bytes
        std::size_t max_bundles_request_bytes = BundlesHandler::default_max_body_bytes;
        // Those a page may change its application's store, or make a bundle,
        // at, besides this machine's name and the address reached
        // (network.config_hosts).
        std::vector<std::string> hosts;
        // network.max_incoming_connections
        std::size_t max_connections = web::Server::default_max_connections;
        // network.idle_timeout_seconds
        Milliseconds idle_timeout_ms = web::Server::default_idle_timeout_ms;
        // network.max_connections_per_address
        std::size_t max_connections_per_address =
            web::Server::default_max_connections_per_address;
        // network.header_timeout_seconds
        Milliseconds head_timeout_ms = web::Server::default_head_timeout_ms;
        // network.min_bytes_per_second
        std::size_t min_bytes_per_second = web::Server::default_min_bytes_per_second;
        // network.slow_grace_seconds
        Milliseconds slow_grace_ms = web::Server::default_slow_grace_ms;
        // network.max_header_bytes
        std::size_t max_head_bytes = web::Server::default_max_head_bytes;
        // network.listen_backlog
        int backlog = web::Server::default_backlog;
    };

    // identity and registry, whose applications are served from store, must
    // outlive this. Applications' stores are kept in data_dir. Throws
    // std::invalid_argument for a setting it cannot use, and
    // std::system_error when it cannot listen at address.
    Service(const identity::NodeIdentity& identity, const app::Registry& registry,
            const storage::IDataSource::Ptr& store, const std::filesystem::path& data_dir,
            const net::Address& address, Settings settings);
    // Ends every connection, and waits for its threads.
    ~Service();

    // With the port the system picked when address left that to it.
    [[nodiscard]] const net::Address& local_address() const noexcept;

    // Those its node list names the node at until it is given another.
    [[nodiscard]] const std::vector<std::string>& own_endpoints() const noexcept;

    // From now on, a GET of /config's page is redirected to new_config_port
    // (HttpApi §2.3); until then, nothing is served beneath /config. Any
    // thread may call it. Throws std::invalid_argument for port 0.
    void set_config_port(net::Address::Port new_config_port);

    // Its threads hold this object, so it is neither copied nor moved.
    Service(const Service&) = delete;
    Service& operator=(const Service&) = delete;
    Service(Service&&) = delete;
    Service& operator=(Service&&) = delete;

private:
    storage::Arrivals m_arrivals;
    app::Handler m_application_handler;
    BundleReadHandler m_bundle_read_handler;
    DataHandler m_data_handler;
    SeekHandler m_seek_handler;
    std::shared_ptr<storage::SearchAnswers> m_answers;
    SearchHandler m_search_handler;
    SignedHandler m_signed_handler;
    ApplicationsHandler m_applications_handler;
    ClientHandler m_client_handler;
    app::Store m_application_store;
    StoreHandler m_store_handler;
    BundlesHandler m_bundles_handler;
    // Mistaken: cppcheck loses the constructors in files `using` the class.
    // cppcheck-suppress uninitMemberVarNoCtor
    SignatureGuard m_guard;
    // For what m_guard is not in front of: applications' stores, the making of
    // bundles, and what is answered beneath /config.
    identity::MessageSigner m_signer;
    std::atomic<net::Address::Port> m_config_port{0}; // 0 until set_config_port()
    web::ServerThread m_server;
    // Mistaken: cppcheck loses the constructors in files `using` the class.
    // cppcheck-suppress uninitMemberVarNoCtor
    net::Address m_local_address;
    // Naming m_local_address's port, so made after it.
    std::vector<std::string> m_own_endpoints;
    NodesHandler m_nodes_handler;

    // Made last, and so stopped first.
    msg::AsyncChannel m_lists;
};

} // namespace api
