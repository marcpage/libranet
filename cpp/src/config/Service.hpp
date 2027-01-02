#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "BackupReports.hpp"
#include "DialOutcomes.hpp"
#include "app/Handler.hpp"
#include "app/Registry.hpp"
#include "bundle/FileReader.hpp"
#include "bundle/Reader.hpp"
#include "identity/NodeIdentity.hpp"
#include "net/Address.hpp"
#include "peer/PeerConnection.hpp"
#include "storage/Arrivals.hpp"
#include "storage/IDataSource.hpp"
#include "web/ServerThread.hpp"

namespace config {

// /config's port (HttpApi §2.3): a web server at a loopback address, apart
// from the main port, serving only /config, signing every answer as the node.
// cppcheck-suppress noConstructor
class Service {
public:
    // With no port named, /config takes the first port free of the main port
    // + port_step, + 2 * port_step, and so on, as the Python node does.
    static constexpr net::Address::Port port_step = 100;

    struct Settings {
        // network.config_port; 0 has the system pick one.
        std::optional<net::Address::Port> port;
        // Those /config is served as (network.config_hosts).
        std::vector<std::string> hosts;
        // Those peer::Connections dials with.
        peer::PeerConnection::Limits dial_limits;
        // How long past a dial's own time to wait for what came of it.
        DialOutcomes::Milliseconds dial_report_time_ms = DialOutcomes::default_report_time_ms;
        // How the /config application's bundle, and its files, are read.
        // part_settings.retry_after_ms is also how long a client asking for
        // what is not reported yet is told to wait.
        bundle::Reader::Limits bundle_limits;
        bundle::FileReader::Settings part_settings;
    };

    // own_endpoints are those the node list names the node at. identity and
    // registry, whose /config application is served from store, must outlive
    // this. Throws std::invalid_argument when no port is named and none is
    // left above the main port, for no own_endpoints, or for a setting it
    // cannot use, as a host holding a NUL, and std::system_error when it
    // cannot listen.
    Service(const identity::NodeIdentity& identity, app::Registry& registry,
            const storage::IDataSource::Ptr& store, const std::filesystem::path& data_dir,
            const net::Address& main_address, const std::vector<std::string>& own_endpoints,
            Settings settings);
    // Ends every connection, and waits for its threads.
    ~Service();

    // With the port it took.
    [[nodiscard]] const net::Address& local_address() const noexcept;

    // Its threads hold this object, so it is neither copied nor moved.
    Service(const Service&) = delete;
    Service& operator=(const Service&) = delete;
    Service(Service&&) = delete;
    Service& operator=(Service&&) = delete;

private:
    // Made first, and so let go of last, once no handler waits on them.
    BackupReports m_backup_reports;
    DialOutcomes m_dial_outcomes;
    storage::Arrivals m_arrivals;
    // Mistaken: cppcheck loses the constructors in files `using` the class.
    // cppcheck-suppress uninitMemberVarNoCtor
    app::Handler m_application_handler;
    web::ServerThread m_server;
    // Mistaken: cppcheck loses the constructors in files `using` the class.
    // cppcheck-suppress uninitMemberVarNoCtor
    net::Address m_local_address;
};

} // namespace config
