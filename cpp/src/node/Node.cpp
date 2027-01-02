#include "Node.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "SeedReader.hpp"
#include "SettingsFile.hpp"
#include "SettingsReader.hpp"
#include "StopSignals.hpp"
#include "api/DataHandler.hpp"
#include "api/Service.hpp"
#include "app/Shipped.hpp"
#include "backup/Build.hpp"
#include "backup/Restore.hpp"
#include "backup/Schedule.hpp"
#include "bundle/AttributeTransfer.hpp"
#include "config/Service.hpp"
#include "eviction/Evictor.hpp"
#include "identity/BackupSecret.hpp"
#include "identity/KnownKeys.hpp"
#include "identity/MessageVerifier.hpp"
#include "identity/NodeIdentity.hpp"
#include "io/Directories.hpp"
#include "logger/Logger.hpp"
#include "net/Address.hpp"
#include "peer/Buckets.hpp"
#include "peer/Connections.hpp"
#include "peer/Fetch.hpp"
#include "peer/HandOff.hpp"
#include "peer/PeerConnection.hpp"
#include "peer/Pusher.hpp"
#include "peer/SeekFulfiller.hpp"
#include "peer/Seeker.hpp"
#include "protocol/Body.hpp"
#include "stats/Recorder.hpp"
#include "storage/AnnouncingStore.hpp"
#include "storage/ArchiveSource.hpp"
#include "storage/CombinedSource.hpp"
#include "storage/Departures.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"
#include "storage/ShunnedContent.hpp"
#include "types/SharedSettings.hpp"
#include "web/Server.hpp"

using api::DataHandler;
using api::Service;
using app::Shipped;
using backup::Build;
using backup::Restore;
using backup::Schedule;
using bundle::AttributeTransfer;
using eviction::Evictor;
using identity::BackupSecret;
using identity::KnownKeys;
using identity::MessageVerifier;
using io::Directories;
using logger::Logger;
using net::Address;
using node::Node;
using node::SeedReader;
using node::SettingsFile;
using node::SettingsReader;
using node::StopSignals;
using peer::Buckets;
using peer::Connections;
using peer::Fetch;
using peer::PeerConnection;
using peer::Seeker;
using peer::SeekFulfiller;
using protocol::Body;
using stats::Recorder;
using std::any_of;
using std::array;
using std::find;
using std::invalid_argument;
using std::make_shared;
using std::nullopt;
using std::numeric_limits;
using std::optional;
using std::runtime_error;
using std::size_t;
using std::string;
using std::to_string;
using std::vector;
using std::chrono::duration_cast;
using std::chrono::milliseconds;
using std::chrono::seconds;
using std::filesystem::create_directories;
using std::filesystem::path;
using storage::AnnouncingStore;
using storage::ArchiveSource;
using storage::CombinedSource;
using storage::Departures;
using storage::IDataSource;
using storage::Identifier;
using storage::ShunnedContent;
using types::app_wait_setting;
using types::backup_interval_setting;
using types::broadcast_hold_setting;
using types::bucket_prefix_bits_setting;
using types::candidates_timeout_setting;
using types::config_hosts_setting;
using types::connect_timeout_setting;
using types::derive_interval_setting;
using types::failed_hold_setting;
using types::max_address_failures_setting;
using types::max_bundle_bytes_setting;
using types::max_cached_bundles_setting;
using types::max_candidates_setting;
using types::max_hand_offs_setting;
using types::max_node_failures_setting;
using types::max_object_bytes_setting;
using types::min_neighborhood_setting;
using types::min_outgoing_setting;
using types::neighborhood_prefix_bits_setting;
using types::next_peer_delay_setting;
using types::pipeline_depth_setting;
using types::provisional_trust_attempts_setting;
using types::request_timeout_setting;
using types::retry_after_setting;
using types::retry_delay_setting;
using types::search_cache_ttl_setting;
using types::search_passes_setting;
using types::search_workers_setting;
using types::seek_entry_ttl_setting;
using types::seek_refresh_setting;
using types::signature_clock_skew_setting;
using types::signature_max_age_setting;
using types::storage_check_interval_setting;
using types::storage_stall_setting;
using types::stored_grace_setting;
using types::turned_away_rest_setting;
using web::Server;

namespace {

using Milliseconds = milliseconds;
using Zero = SettingsReader::Zero;

// The settings named more than once, but only here, as the Python node names
// them.
constexpr auto data_dir_setting = "storage.data_dir";
constexpr auto listen_address_setting = "network.listen_address";
constexpr auto listen_port_setting = "network.listen_port";
constexpr auto config_port_setting = "network.config_port";
constexpr auto log_level_setting = "logging.level";
constexpr auto info_files_setting = "logging.info_files";
constexpr auto debug_files_setting = "logging.debug_files";
constexpr auto check_interval_setting = "peers.check_interval_seconds";

// The settings logged whether the file gives them or not.
constexpr array always_logged{
    data_dir_setting,
    listen_address_setting,
    listen_port_setting,
    log_level_setting,
};

// The Python node's defaults: every address, IPv6 and IPv4; port 8080; and
// lines at INFO and more severe.
constexpr auto default_listen_address = Address::every_address;
constexpr Address::Port default_listen_port = 8080;
constexpr auto default_log_level = "INFO";

// The hosts /config is served as when the settings name none, as the Python
// node's: those a browser on this machine reaches it by. It is served as the
// name this machine gives itself too, whatever they name (web::SiteChecks).
constexpr array default_config_hosts{
    Address::localhost,
    Address::ipv4_loopback,
    Address::ipv6_loopback,
};

// The extended attributes builds and backups leave out when the settings name
// none, as the Python node's: on macOS, those that describe the copy on this
// machine, and on Linux, each that only a privileged user may set.
constexpr array default_excluded_xattrs{
    "com.apple.quarantine",
    "com.apple.lastuseddate#PS",
    "com.apple.macl",
    "com.apple.provenance",
    "com.apple.metadata:kMDLabel_*",
    "security.*",
    "system.*",
    "trusted.*",
};

// The directories in the data directory that hold content.
constexpr auto cas_directory_name = "cas";
constexpr auto incoming_directory_name = "incoming";

// The files in the data directory that hold the node's key, and what the
// recorder remembers.
constexpr auto key_file_name = "node-key.pem";
constexpr auto database_file_name = "libranet.sqlite3";

// The most bits a search may need to match, as the Python node's
// TARGET_BITS: those of a SHA-256 hash.
constexpr size_t max_search_bits = 256;

// The most bits a bucket's prefix may have, as the Python node allows.
constexpr size_t max_prefix_bits = Buckets::ExpectedSizes::max_prefix_bits;

// The fewest bytes the lists served may be held to, as the Python node
// allows, and the most, as the protocol allows (HttpApi §10.6, §10.7.1).
constexpr size_t min_list_bytes = 64;
constexpr size_t max_list_bytes = Body::max_size;

// How long a peer's web server, the Python node's, or this node's unless its
// settings say otherwise, lets a connection be idle before it closes it: a
// node's seek list must be read more often than that, to keep it open.
constexpr Milliseconds peer_idle_timeout_ms = Server::default_idle_timeout_ms;

// Throws invalid_argument, naming setting, unless there are buckets enough
// for connections, as prefix_bits has.
void check_buckets(const char* setting, size_t connections, size_t prefix_bits) {
    const auto buckets = size_t{1} << prefix_bits;

    if (connections > buckets) {
        throw invalid_argument(string(setting) + ": must be no more than the " + to_string(buckets)
                               + " buckets of " + to_string(prefix_bits) + " bits, not "
                               + to_string(connections));
    }
}

// Throws invalid_argument, naming setting, unless hold_ms outlasts a search,
// which lasts a retry after for each pass after the first, as the peers'
// searches last on a network whose nodes are set alike (HighLevelDesign
// §4.7).
void check_outlasts_searches(const char* setting, Milliseconds hold_ms, size_t passes,
                             Milliseconds retry_after_ms) {
    const auto longest_ms = retry_after_ms * static_cast<Milliseconds::rep>(passes - 1);

    if (hold_ms <= longest_ms) {
        throw invalid_argument(string(setting) + ": must be longer than the "
                               + to_string(longest_ms.count()) + " ms a search may last: "
                               + search_passes_setting + " less one, times "
                               + retry_after_setting);
    }
}

// The settings with the web server asking fetch whether it looks for content
// it does not hold, departures what the node is handing off, and shunned what
// its searches leave out.
Service::Settings with_functions(Service::Settings settings, const Fetch& fetch,
                                 const Departures::Ptr& departures,
                                 ShunnedContent::Ptr shunned) {
    settings.is_held_off = [&fetch](const Identifier& identifier) {
        return fetch.is_held_off(identifier);
    };
    settings.is_departing = [departures](const Identifier& identifier) {
        return departures->includes(identifier);
    };
    settings.shunned = std::move(shunned);
    return settings;
}

// The settings with what shunned names left out of what peers are told.
Connections::Settings with_shunned(Connections::Settings settings, ShunnedContent::Ptr shunned) {
    settings.fulfiller.shunned = std::move(shunned);
    return settings;
}

// Gives the sessions with the nodes connections has connected to, as they
// are when asked.
Fetch::Peers sessions_of(const Connections& connections) {
    return [&connections] { return connections.open_sessions(); };
}

Logger::Level log_level(SettingsReader& settings) {
    const auto level = settings.text(log_level_setting, default_log_level);

    if ("CRITICAL" == level) {
        return Logger::Level::Fatal;
    }

    if ("ERROR" == level) {
        return Logger::Level::Error;
    }

    if ("WARNING" == level) {
        return Logger::Level::Warning;
    }

    if ("INFO" == level) {
        return Logger::Level::Info;
    }

    if ("DEBUG" == level) {
        return Logger::Level::Debug;
    }

    throw invalid_argument(string(log_level_setting)
                           + ": must be CRITICAL, ERROR, WARNING, INFO, or DEBUG, not '" + level
                           + "'");
}

// Has the log show lines at file_level of the source files name lists too,
// each by a part of its path, or, with a - before that, as one left out. Does
// nothing for an empty list, or where level, the log's, shows them already.
void show_files(SettingsReader& settings, const char* name, Logger::Level file_level,
                Logger::Level level) {
    string pattern;

    for (const auto& file : settings.list(name, {})) {
        if (file.empty()) {
            throw invalid_argument(string(name) + ": a file must not be empty");
        }

        pattern += (pattern.empty() ? "" : ";") + file;
    }

    if (!pattern.empty() && level < file_level) {
        Logger::set_level(file_level, pattern);
    }
}

// The log level the settings give, set for the log before the node makes
// anything, so that what its parts log as they are made is shown.
Logger::Level applied_log_level(SettingsReader& settings) {
    const auto level = log_level(settings);

    Logger::reset_levels(level);
    show_files(settings, info_files_setting, Logger::Level::Info, level);
    show_files(settings, debug_files_setting, Logger::Level::Debug, level);
    return level;
}

// The user's data directory for libranet, as the Python node finds it with
// platformdirs.
path default_data_dir() {
    const auto data_dir = Directories::user_app_data();

    if (!data_dir) {
        throw invalid_argument(string(data_dir_setting)
                               + ": must be given, as HOME is not set to find the default");
    }

    return *data_dir / "libranet";
}

path data_dir(SettingsReader& settings) {
    auto directory = settings.text(data_dir_setting, default_data_dir());

    if (directory.empty()) {
        throw invalid_argument(string(data_dir_setting) + ": must not be empty");
    }

    return directory;
}

// Its port may be 0, for one the system picks.
Address listen_address(SettingsReader& settings) {
    return {settings.text(listen_address_setting, default_listen_address),
            settings.whole_number(listen_port_setting, default_listen_port, 0)};
}

// The port /config listens on, from 0, for a port the system picks, to
// 65535, but never main_port itself; or none, for /config to take the first
// port free above main_port, which must then leave one, as the Python node
// asks.
optional<Address::Port> config_port(SettingsReader& settings, Address::Port main_port) {
    constexpr auto step = config::Service::port_step;
    const auto max_port = numeric_limits<Address::Port>::max();
    const auto given = settings.optional_whole_number(config_port_setting, 0, max_port);

    if (!given) {
        if (main_port > max_port - step) {
            throw invalid_argument(string(config_port_setting) + ": must be set, as "
                                   + listen_port_setting + ", " + to_string(main_port)
                                   + ", leaves no port " + to_string(step)
                                   + " above it for /config");
        }

        return nullopt;
    }

    const auto port = static_cast<Address::Port>(*given);

    if (0 != port && main_port == port) {
        throw invalid_argument(string(config_port_setting) + ": must not be "
                               + listen_port_setting + ", " + to_string(port));
    }

    return port;
}

// The shell-style patterns name gives, or fallback when the settings do not
// give it. Turned down here when one, a kind of thing, holds a NUL, as the
// part that takes them would only once the node's other parts are made.
vector<string> patterns(SettingsReader& settings, const char* name, vector<string> fallback,
                        const char* kind) {
    auto given = settings.list(name, std::move(fallback));
    const auto holds_nul = [](const string& pattern) {
        return string::npos != pattern.find('\0');
    };

    if (any_of(given.begin(), given.end(), holds_nul)) {
        throw invalid_argument(string(name) + ": " + kind + " must not hold a NUL");
    }

    return given;
}

// The hosts /config is served as, as shell-style patterns: the list the
// settings give, which may be empty, or the Python node's when they give
// none.
vector<string> config_hosts(SettingsReader& settings) {
    return patterns(settings, config_hosts_setting,
                    {default_config_hosts.begin(), default_config_hosts.end()}, "a host");
}

// How long a client is asked to wait: whole seconds, as Retry-After carries
// them (HttpApi §5.2).
Milliseconds retry_after(SettingsReader& settings, Milliseconds fallback_ms) {
    const auto fallback_seconds =
        duration_cast<seconds>(fallback_ms).count();

    return seconds(settings.whole_number(retry_after_setting, fallback_seconds, 0,
                                         SettingsReader::max_seconds));
}

// How old a signature may be.
MessageVerifier::Window window_settings(SettingsReader& settings) {
    MessageVerifier::Window window;

    window.max_age_ms = settings.seconds(signature_max_age_setting, window.max_age_ms);
    window.clock_skew_ms = settings.seconds(signature_clock_skew_setting,
                                            window.clock_skew_ms, Zero::Allowed);
    return window;
}

// service with how many clients the web server serves at once, and how long
// and how much of a request it takes from each.
Service::Settings with_connection_limits(SettingsReader& settings, Service::Settings service) {
    service.max_connections =
        settings.whole_number("network.max_incoming_connections", service.max_connections, 1);
    service.idle_timeout_ms =
        settings.seconds("network.idle_timeout_seconds", service.idle_timeout_ms);
    service.max_connections_per_address = settings.whole_number(
        "network.max_connections_per_address", service.max_connections_per_address, 1);
    service.head_timeout_ms =
        settings.seconds("network.header_timeout_seconds", service.head_timeout_ms);
    service.min_bytes_per_second =
        settings.whole_number("network.min_bytes_per_second", service.min_bytes_per_second, 1);
    service.slow_grace_ms =
        settings.seconds("network.slow_grace_seconds", service.slow_grace_ms);
    service.max_head_bytes =
        settings.whole_number("network.max_header_bytes", service.max_head_bytes, 1);
    service.backlog = settings.whole_number("network.listen_backlog", service.backlog, 1);
    return service;
}

// How the web server answers, and what it holds and takes.
Service::Settings service_settings(SettingsReader& settings) {
    Service::Settings service;

    service.retry_after_ms = retry_after(settings, service.retry_after_ms);
    service.search_min_bits = settings.whole_number("storage.search_min_bits",
                                                    service.search_min_bits, 0, max_search_bits);
    service.max_search_results =
        settings.whole_number("storage.max_search_results", service.max_search_results, 1);
    service.search_cache_ttl_ms =
        settings.seconds(search_cache_ttl_setting, service.search_cache_ttl_ms);
    service.window = window_settings(settings);
    service.provisional_trust_attempts = settings.whole_number(
        provisional_trust_attempts_setting, service.provisional_trust_attempts, 2);
    service.max_tracked_signers =
        settings.whole_number("identity.max_tracked_signers", service.max_tracked_signers, 1);
    service.max_decompressed_list_bytes = settings.whole_number(
        "storage.max_decompressed_list_bytes", service.max_decompressed_list_bytes, 1);
    // The Python node's limit on a bundle once decompressed: this node holds
    // all the content it is sent to it.
    service.max_decompressed_content_bytes =
        settings.whole_number(max_bundle_bytes_setting, service.max_decompressed_content_bytes, 1);
    service.app_wait_ms =
        settings.seconds(app_wait_setting, service.app_wait_ms, Zero::Allowed);
    service.read_ahead_parts =
        settings.whole_number("network.read_ahead_parts", service.read_ahead_parts, 0);
    service.max_cached_bundles =
        settings.whole_number(max_cached_bundles_setting, service.max_cached_bundles, 1);
    service.max_object_bytes =
        settings.whole_number(max_object_bytes_setting, service.max_object_bytes, 1,
                              DataHandler::protocol_max_body_bytes);
    service.max_served_list_bytes =
        settings.whole_number("stats.max_list_bytes", service.max_served_list_bytes, min_list_bytes,
                              max_list_bytes);
    service.max_application_store_bytes = settings.whole_number(
        "storage.max_application_store_bytes", service.max_application_store_bytes, 1);
    // A page changes its application's store as /config is served.
    service.hosts = config_hosts(settings);
    return with_connection_limits(settings, std::move(service));
}

// The searches of the peers for content, waiting and holding as much as
// service does.
Fetch::Settings fetch_settings(SettingsReader& settings, const Service::Settings& service) {
    Fetch::Settings fetch;

    fetch.retry_after_ms = service.retry_after_ms;
    fetch.passes = settings.whole_number(search_passes_setting, fetch.passes, 2);
    fetch.failed_search_hold_ms =
        settings.seconds(failed_hold_setting, fetch.failed_search_hold_ms);
    fetch.next_peer_delay_ms = settings.seconds(next_peer_delay_setting, fetch.next_peer_delay_ms);
    fetch.longest_wait_ms =
        settings.seconds("peers.max_peer_wait_seconds", fetch.longest_wait_ms);
    fetch.max_decompressed_content_bytes = service.max_decompressed_content_bytes;
    check_outlasts_searches(failed_hold_setting, fetch.failed_search_hold_ms, fetch.passes,
                            fetch.retry_after_ms);
    return fetch;
}

// The searches of the peers for prefixes, in as many passes, as far apart, as
// fetch makes for content.
Seeker::Settings seeker_settings(SettingsReader& settings, const Service::Settings& service,
                                 const Fetch::Settings& fetch) {
    Seeker::Settings seeker;
    auto& search = seeker.search;

    search.passes = fetch.passes;
    search.pass_interval_ms = fetch.retry_after_ms;
    search.relays = settings.whole_number("peers.search_relays", search.relays, 0);
    search.hold_ms = settings.seconds(broadcast_hold_setting, search.hold_ms);
    search.max_decompressed_list_bytes = service.max_decompressed_list_bytes;
    seeker.workers = settings.whole_number(search_workers_setting, seeker.workers, 1);
    seeker.check_interval_ms = settings.seconds(check_interval_setting, seeker.check_interval_ms);
    check_outlasts_searches(broadcast_hold_setting, search.hold_ms, search.passes,
                            search.pass_interval_ms);
    return seeker;
}

// How many nodes the node connects to, and the buckets they are spread over.
Buckets::ExpectedSizes bucket_settings(SettingsReader& settings) {
    Buckets::ExpectedSizes sizes;

    sizes.min_primary_connections =
        settings.whole_number(min_outgoing_setting, sizes.min_primary_connections, 1);
    sizes.primary_prefix_bits = settings.whole_number(
        bucket_prefix_bits_setting, sizes.primary_prefix_bits, 1, max_prefix_bits);
    sizes.min_secondary_connections =
        settings.whole_number(min_neighborhood_setting, sizes.min_secondary_connections, 0);
    sizes.secondary_prefix_bits =
        settings.whole_number(neighborhood_prefix_bits_setting, sizes.secondary_prefix_bits, 1,
                              max_prefix_bits);
    check_buckets(min_outgoing_setting, sizes.min_primary_connections, sizes.primary_prefix_bits);
    check_buckets(min_neighborhood_setting, sizes.min_secondary_connections,
                  sizes.secondary_prefix_bits);
    return sizes;
}

// What the node does with the seek lists of the nodes it connects to.
SeekFulfiller::Settings fulfiller_settings(SettingsReader& settings,
                                           const Service::Settings& service) {
    SeekFulfiller::Settings fulfiller;

    fulfiller.refresh_ms = settings.seconds(seek_refresh_setting, fulfiller.refresh_ms);
    fulfiller.search_min_bits = service.search_min_bits;
    fulfiller.max_search_results = service.max_search_results;
    fulfiller.pipeline_depth =
        settings.whole_number(pipeline_depth_setting, fulfiller.pipeline_depth, 1);
    fulfiller.max_decompressed_list_bytes = service.max_decompressed_list_bytes;

    if (fulfiller.refresh_ms >= peer_idle_timeout_ms) {
        throw invalid_argument(string(seek_refresh_setting) + ": must be less than the "
                               + to_string(duration_cast<seconds>(
                                               peer_idle_timeout_ms)
                                               .count())
                               + " seconds a connection may be idle");
    }

    return fulfiller;
}

// The connections', to seeds first, as --seed gives them, and then to those of
// the seed file.
Connections::Settings connections_settings(SettingsReader& settings,
                                           const Service::Settings& service,
                                           const vector<string>& seeds) {
    Connections::Settings connections;

    connections.sizes = bucket_settings(settings);
    connections.limits.connect_timeout_ms =
        settings.seconds(connect_timeout_setting, connections.limits.connect_timeout_ms);
    connections.limits.request_timeout_ms =
        settings.seconds(request_timeout_setting, connections.limits.request_timeout_ms);
    connections.limits.answer.max_body_bytes = service.max_object_bytes;
    connections.max_decompressed_content_bytes = service.max_decompressed_content_bytes;
    connections.rests.retry_delay_ms =
        settings.seconds(retry_delay_setting, connections.rests.retry_delay_ms);
    connections.rests.turned_away_rest_ms =
        settings.seconds(turned_away_rest_setting, connections.rests.turned_away_rest_ms);
    connections.seeds = SeedReader::read(settings, seeds);
    connections.check_interval_ms =
        settings.seconds(check_interval_setting, connections.check_interval_ms);
    connections.fulfiller = fulfiller_settings(settings, service);
    return connections;
}

Evictor::Settings evictor_settings(SettingsReader& settings) {
    Evictor::Settings evictor;

    evictor.max_storage_bytes = settings.optional_whole_number("storage.max_storage_bytes", 0);
    evictor.min_free_bytes =
        settings.whole_number("storage.min_free_bytes", evictor.min_free_bytes, 0);
    evictor.max_hand_offs = settings.whole_number(max_hand_offs_setting, evictor.max_hand_offs, 1);
    evictor.stored_grace_ms =
        settings.seconds(stored_grace_setting, evictor.stored_grace_ms, Zero::Allowed);
    evictor.candidates_timeout_ms =
        settings.seconds(candidates_timeout_setting, evictor.candidates_timeout_ms);
    evictor.check_interval_ms =
        settings.seconds(storage_check_interval_setting, evictor.check_interval_ms);
    return evictor;
}

Recorder::Settings recorder_settings(SettingsReader& settings) {
    Recorder::Settings recorder;

    recorder.derive_interval_ms =
        settings.seconds(derive_interval_setting, recorder.derive_interval_ms);
    recorder.seek_entry_ttl_ms =
        settings.seconds(seek_entry_ttl_setting, recorder.seek_entry_ttl_ms);
    recorder.max_candidates =
        settings.whole_number(max_candidates_setting, recorder.max_candidates, 1);
    recorder.eviction_floors.factor =
        settings.fraction("storage.eviction_factor_floor", recorder.eviction_floors.factor);
    recorder.eviction_floors.size =
        settings.fraction("storage.eviction_size_factor_floor", recorder.eviction_floors.size);
    recorder.limits.max_address_failures = settings.whole_number(
        max_address_failures_setting, recorder.limits.max_address_failures, 1);
    recorder.limits.max_node_failures =
        settings.whole_number(max_node_failures_setting, recorder.limits.max_node_failures, 1);
    return recorder;
}

// How /config is served: on port and as hosts, dialing as connections do,
// waiting report_time_ms more for what came of it, and with its application
// read as service reads the others.
config::Service::Settings config_settings(optional<Address::Port> port, vector<string> hosts,
                                          Milliseconds report_time_ms,
                                          const Connections::Settings& connections,
                                          const Service::Settings& service) {
    config::Service::Settings settings;

    settings.port = port;
    settings.hosts = std::move(hosts);
    settings.dial_limits = connections.limits;
    settings.dial_report_time_ms = report_time_ms;
    settings.bundle_limits.max_bundle_bytes = service.max_decompressed_content_bytes;
    settings.bundle_limits.max_cached_bundles = service.max_cached_bundles;
    settings.part_settings.part_wait_ms = service.app_wait_ms;
    settings.part_settings.retry_after_ms = service.retry_after_ms;
    settings.part_settings.read_ahead_parts = service.read_ahead_parts;
    settings.part_settings.max_part_bytes = service.max_decompressed_content_bytes;
    return settings;
}

// The data directory's cas/, where content is stored, and incoming/, made if
// they are not there, with each directory in incoming/ read too.
CombinedSource::Ptr open_data_store(const path& directory) {
    const auto cas = directory / cas_directory_name;
    const auto incoming = directory / incoming_directory_name;
    auto store = CombinedSource::create();

    create_directories(cas);
    create_directories(incoming);
    store->add(cas);
    store->add_subdirectories(incoming);
    return store;
}

// How folders are built: into objects no larger than the node takes, and
// without the node's own directories, each named as it may be a symlink to
// one outside directory.
Build::Settings build_settings(const path& directory, const Service::Settings& service,
                               size_t max_layers, const vector<string>& excluded_xattrs) {
    return {
        service.max_object_bytes,
        max_layers,
        service.max_decompressed_content_bytes,
        AttributeTransfer(excluded_xattrs),
        {directory, directory / cas_directory_name, directory / incoming_directory_name},
    };
}

// How long restores wait for what the node does not hold. They ask for it
// often enough that it stays in the seek list, whose entries last
// seek_entry_ttl_ms.
Restore::Pace restore_pace(SettingsReader& settings, Milliseconds seek_entry_ttl_ms) {
    constexpr auto asks_per_entry = 2;

    return {
        seek_entry_ttl_ms / asks_per_entry,
        settings.seconds("backup.restore_stall_seconds", Restore::Pace::default_give_up_after_ms),
        settings.seconds("backup.restore_resume_seconds", Restore::Pace::default_resume_after_ms,
                         Zero::Allowed),
    };
}

// How folders are kept backed up: each as build has it built, and as often as
// interval_ms unless its job says otherwise.
Schedule::Settings schedule_settings(Build::Settings build, Milliseconds interval_ms) {
    return {
        {
            build.max_object_bytes,
            build.max_layers,
            build.max_bundle_bytes,
            std::move(build.attribute_transfer),
            std::move(build.ignored),
        },
        interval_ms,
    };
}

// What kept holds, then what each of archives does, but for those that cannot
// be opened, and then what the node ships. Nothing is put among the last two.
CombinedSource::Ptr with_read_only_content(const IDataSource::Ptr& kept,
                                           const vector<string>& archives,
                                           const Shipped& shipped) {
    auto store = CombinedSource::create();

    store->add(kept);

    for (const auto& file : archives) {
        try {
            store->add(ArchiveSource::create(file));
        } catch (const runtime_error& error) {
            lErr << error.what();
        }
    }

    store->add(shipped.source());
    return store;
}

// Each setting the file gives that the node uses, but for those logged
// whether it gives them or not; and each it does not use, as a mistyped name
// would be.
void log_given_settings(const SettingsReader& settings) {
    for (const auto& name : settings.names()) {
        if (!settings.is_used(name)) {
            lWarn << "Setting not used:" << name;
        } else if (find(always_logged.begin(), always_logged.end(), name)
                   == always_logged.end()) {
            lInfo << name << "=" << settings.given_text(name);
        }
    }
}

} // namespace

namespace node {

void Node::run(const SettingsFile& settings, const vector<string>& seeds) {
    const StopSignals stop_signals;
    const Node node(settings, seeds);
    const auto signal = stop_signals.wait();

    lInfo << "Stopping on" << signal;
}

Node::Node(const SettingsFile& settings, const vector<string>& seeds)
    : Node(SettingsReader(settings), seeds) {}

Node::~Node() {
    m_connections.close();
    m_storage_gate.stop();
}

const Address& Node::local_address() const noexcept {
    return m_service.local_address();
}

Node::Node(SettingsReader settings, const vector<string>& seeds)
    : m_log_level(applied_log_level(settings))
    , m_data_dir(data_dir(settings))
    , m_listen_address(listen_address(settings))
    , m_config_port(config_port(settings, m_listen_address.port()))
    , m_config_hosts(config_hosts(settings))
    , m_archives(settings.list("storage.archives", {}))
    , m_settings(_settings_of(settings, seeds))
    , m_data_store(open_data_store(m_data_dir))
    , m_store(with_read_only_content(m_data_store, m_archives, m_shipped))
    , m_identity(m_data_dir / key_file_name, *m_store)
    , m_shunned(make_shared<ShunnedContent>())
    , m_fetch(m_store, sessions_of(m_connections), m_settings.fetch)
    , m_departures(make_shared<Departures>())
    , m_registry(m_data_dir, m_shipped.bundles())
    , m_service(m_identity, m_registry, m_store, m_data_dir, m_listen_address,
                with_functions(m_settings.service, m_fetch, m_departures, m_shunned))
    , m_connections(m_identity, m_service.own_endpoints(), m_store,
                    MessageVerifier(make_shared<KnownKeys>(m_store), m_settings.service.window),
                    with_shunned(m_settings.connections, m_shunned))
    , m_config(m_identity, m_registry, m_store, m_data_dir,
               Address(m_listen_address.host(), m_service.local_address().port()),
               m_service.own_endpoints(),
               config_settings(m_config_port, m_config_hosts, m_settings.dial_report_time_ms,
                               m_settings.connections, m_settings.service))
    , m_seeker(m_fetch, sessions_of(m_connections), m_settings.seeker)
    , m_pusher(m_store, sessions_of(m_connections),
               m_settings.connections.fulfiller.pipeline_depth)
    , m_hand_off(m_store, sessions_of(m_connections))
    , m_storage_gate(m_settings.storage_stall_ms)
    , m_evictor(m_identity.id(), m_data_store, m_departures,
                Evictor::Peers{
                    [this](const Identifier& identifier) {
                        return m_hand_off.hand_off(identifier);
                    },
                    [this] { return m_connections.connected_ids(); },
                },
                Evictor::free_space_in(m_data_dir), m_settings.evictor)
    , m_recorder(m_data_store, m_data_dir / database_file_name, m_identity.id(),
                 m_service.own_endpoints(), m_settings.recorder)
    , m_backup_secret(make_shared<BackupSecret>(m_data_dir))
    , m_tasks(make_shared<AnnouncingStore>(m_data_store, m_identity.id(), m_storage_gate),
              make_shared<AnnouncingStore>(m_store, m_identity.id(), m_storage_gate),
              m_backup_secret,
              {
                  build_settings(m_data_dir, m_settings.service, m_settings.max_update_layers,
                                 m_settings.excluded_xattrs),
                  m_settings.restore_pace,
              })
    , m_schedule(make_shared<AnnouncingStore>(m_data_store, m_identity.id(), m_storage_gate),
                 m_data_dir, m_backup_secret,
                 schedule_settings(build_settings(m_data_dir, m_settings.service,
                                                  m_settings.max_update_layers,
                                                  m_settings.excluded_xattrs),
                                   m_settings.backup_interval_ms)) {
    m_service.set_config_port(m_config.local_address().port());
    lInfo << data_dir_setting << "=" << m_data_dir.string();
    lInfo << listen_address_setting << "=" << m_listen_address.host();
    lInfo << listen_port_setting << "=" << m_listen_address.port();
    lInfo << log_level_setting << "=" << settings.text(log_level_setting, default_log_level);
    log_given_settings(settings);
    lInfo << "Seeds:" << m_settings.connections.seeds.size();
    lInfo << "Node id:" << m_identity.id().to_string();
    lInfo << "Listening on" << local_address().to_string();
}

Node::PartSettings Node::_settings_of(SettingsReader& settings, const vector<string>& seeds) {
    PartSettings parts;

    parts.service = service_settings(settings);
    parts.fetch = fetch_settings(settings, parts.service);
    parts.seeker = seeker_settings(settings, parts.service, parts.fetch);
    parts.connections = connections_settings(settings, parts.service, seeds);
    parts.fetch.min_bytes_per_second =
        PeerConnection::slowest_in_time(parts.connections.limits);
    parts.dial_report_time_ms =
        settings.seconds("network.dial_report_seconds", parts.dial_report_time_ms, Zero::Allowed);
    parts.evictor = evictor_settings(settings);
    parts.recorder = recorder_settings(settings);
    parts.restore_pace = restore_pace(settings, parts.recorder.seek_entry_ttl_ms);
    parts.storage_stall_ms = settings.seconds(storage_stall_setting, parts.storage_stall_ms);
    parts.max_update_layers =
        settings.whole_number("backup.max_update_layers", parts.max_update_layers, 0);
    parts.excluded_xattrs =
        patterns(settings, "backup.excluded_xattrs",
                 {default_excluded_xattrs.begin(), default_excluded_xattrs.end()}, "a pattern");
    parts.backup_interval_ms =
        settings.seconds(backup_interval_setting, parts.backup_interval_ms);
    return parts;
}

} // namespace node
