#pragma once

#include <cstddef>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "SettingsFile.hpp"
#include "SettingsReader.hpp"
#include "api/Service.hpp"
#include "app/Registry.hpp"
#include "app/Shipped.hpp"
#include "backup/Build.hpp"
#include "backup/Restore.hpp"
#include "backup/Schedule.hpp"
#include "backup/Tasks.hpp"
#include "config/DialOutcomes.hpp"
#include "config/Service.hpp"
#include "eviction/Evictor.hpp"
#include "identity/BackupSecret.hpp"
#include "identity/NodeIdentity.hpp"
#include "logger/Logger.hpp"
#include "net/Address.hpp"
#include "peer/Connections.hpp"
#include "peer/Fetch.hpp"
#include "peer/HandOff.hpp"
#include "peer/Pusher.hpp"
#include "peer/Seeker.hpp"
#include "stats/Recorder.hpp"
#include "storage/CombinedSource.hpp"
#include "storage/Departures.hpp"
#include "storage/IDataSource.hpp"
#include "storage/ShunnedContent.hpp"
#include "storage/StorageGate.hpp"

namespace node {

// A Libranet node, with the Python node's settings and defaults.
class Node {
public:
    // Runs a node until the process is sent SIGINT or SIGTERM, which are held
    // back from every thread it starts.
    static void run(const SettingsFile& settings, const std::vector<std::string>& seeds = {});

    // Each of seeds is as --seed gives it: URL[=ID]. Throws
    // std::invalid_argument for a setting or seed it cannot use, before it
    // makes anything; std::system_error or std::runtime_error when it cannot
    // lay out its data directory, keep its key, or listen; and db::SqliteError
    // when it cannot open its database.
    explicit Node(const SettingsFile& settings, const std::vector<std::string>& seeds = {});

    // With the port the system picked when the settings left that to it.
    [[nodiscard]] const net::Address& local_address() const noexcept;

    // Closes the connections to the peers first, so that no part waits for a
    // peer's answer as it stops, and has no build or backup wait for room in
    // storage.
    ~Node();

    Node(const Node&) = delete;
    Node& operator=(const Node&) = delete;
    Node(Node&&) = delete;
    Node& operator=(Node&&) = delete;

private:
    struct PartSettings {
        api::Service::Settings service;
        peer::Fetch::Settings fetch;
        peer::Connections::Settings connections;
        peer::Seeker::Settings seeker;
        config::DialOutcomes::Milliseconds dial_report_time_ms =
            config::DialOutcomes::default_report_time_ms;
        eviction::Evictor::Settings evictor;
        stats::Recorder::Settings recorder;
        backup::Restore::Pace restore_pace;
        storage::StorageGate::Milliseconds storage_stall_ms =
            storage::StorageGate::default_stall_ms;
        std::size_t max_update_layers = backup::Build::Settings::default_max_layers;
        // Patterns of those that builds and backups leave out.
        std::vector<std::string> excluded_xattrs;
        backup::Schedule::Milliseconds backup_interval_ms =
            backup::Schedule::Settings::default_interval_ms;
    };

    // Each checked before the node makes anything.
    logger::Logger::Level m_log_level;
    std::filesystem::path m_data_dir;
    net::Address m_listen_address;
    // Unset, /config takes the first port free above the main port.
    std::optional<net::Address::Port> m_config_port;
    std::vector<std::string> m_config_hosts;
    std::vector<std::string> m_archives; // Content archives to read, in order
    PartSettings m_settings;

    app::Shipped m_shipped;
    // What the data directory holds: all that eviction counts, or may let go
    // of.
    storage::CombinedSource::Ptr m_data_store;

    // What the parts share. The fetch asks the connections for the peers,
    // though they are made after it, as only the seeker, made after them and
    // gone before them, uses it.
    storage::CombinedSource::Ptr m_store; // m_data_store, the archives, then what the node ships
    identity::NodeIdentity m_identity;
    storage::ShunnedContent::Ptr m_shunned;
    // m_store less m_shunned: what pages and peers are answered from.
    storage::IDataSource::Ptr m_unshunned;
    peer::Fetch m_fetch;
    storage::Departures::Ptr m_departures; // What m_evictor hands off, which m_service refuses
    app::Registry m_registry;

    // Each made after those it uses.
    api::Service m_service;
    peer::Connections m_connections;
    // Above m_service's port, and answered by m_connections, so stopped
    // before them.
    config::Service m_config;
    peer::Seeker m_seeker;
    peer::Pusher m_pusher;
    peer::HandOff m_hand_off;
    storage::StorageGate m_storage_gate; // Made first, to hear from m_evictor
    eviction::Evictor m_evictor;
    // Made after the parts above, which hear the lists it posts as it starts.
    stats::Recorder m_recorder;
    std::shared_ptr<identity::BackupSecret> m_backup_secret;
    // Each posts what it stores to the parts above, and its reports to
    // m_config.
    backup::Tasks m_tasks;
    backup::Schedule m_schedule;

    Node(SettingsReader settings, const std::vector<std::string>& seeds);

    [[nodiscard]] static PartSettings _settings_of(SettingsReader& settings,
                                                   const std::vector<std::string>& seeds);
};

} // namespace node
