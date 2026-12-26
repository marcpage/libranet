#include "Node.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <iterator>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "api/DataHandler.hpp"
#include "api/Service.hpp"
#include "app/Shipped.hpp"
#include "config/Service.hpp"
#include "eviction/Evictor.hpp"
#include "http/Url.hpp"
#include "identity/KnownKeys.hpp"
#include "identity/MessageVerifier.hpp"
#include "identity/NodeIdentity.hpp"
#include "io/Directories.hpp"
#include "io/FileReader.hpp"
#include "logger/Logger.hpp"
#include "net/Address.hpp"
#include "node/SettingsFile.hpp"
#include "node/SettingsReader.hpp"
#include "peer/Buckets.hpp"
#include "peer/Connections.hpp"
#include "peer/Fetch.hpp"
#include "peer/HandOff.hpp"
#include "peer/Pusher.hpp"
#include "peer/SeekFulfiller.hpp"
#include "peer/Seeker.hpp"
#include "protocol/NodeList.hpp"
#include "protocol/SeekList.hpp"
#include "stats/Recorder.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"
#include "storage/Manager.hpp"
#include "types/Converter.hpp"
#include "types/Json.hpp"

using api::DataHandler;
using api::Service;
using app::Shipped;
using eviction::Evictor;
using http::Url;
using identity::KnownKeys;
using identity::MessageVerifier;
using io::Directories;
using io::FileReader;
using logger::Logger;
using net::Address;
using node::Node;
using node::SettingsFile;
using node::SettingsReader;
using peer::Buckets;
using peer::Connections;
using peer::Fetch;
using peer::Seeker;
using peer::SeekFulfiller;
using protocol::NodeList;
using protocol::SeekList;
using stats::Recorder;
using std::any_of;
using std::array;
using std::find;
using std::generic_category;
using std::invalid_argument;
using std::make_shared;
using std::nullopt;
using std::numeric_limits;
using std::optional;
using std::runtime_error;
using std::size_t;
using std::string;
using std::string_view;
using std::system_error;
using std::to_string;
using std::vector;
using std::filesystem::create_directories;
using std::filesystem::path;
using storage::IDataSource;
using storage::Identifier;
using storage::Manager;
using types::Converter;
using types::Json;

namespace {

using Milliseconds = std::chrono::milliseconds;
using Seed = Connections::Seed;
using Zero = SettingsReader::Zero;

// The settings named more than once, as the Python node names them. Each other
// is named where it is read.
constexpr auto data_dir_setting = "storage.data_dir";
constexpr auto listen_address_setting = "network.listen_address";
constexpr auto listen_port_setting = "network.listen_port";
constexpr auto config_port_setting = "network.config_port";
constexpr auto config_hosts_setting = "network.config_hosts";
constexpr auto log_level_setting = "logging.level";
constexpr auto retry_after_setting = "network.retry_after_seconds";
constexpr auto min_outgoing_setting = "peers.min_outgoing_connections";
constexpr auto min_neighborhood_setting = "peers.min_neighborhood_connections";
constexpr auto seek_refresh_setting = "peers.seek_refresh_seconds";
constexpr auto search_passes_setting = "peers.search_passes";
constexpr auto failed_hold_setting = "peers.failed_search_hold_seconds";
constexpr auto broadcast_hold_setting = "peers.broadcast_hold_seconds";
constexpr auto seed_file_setting = "peers.seed_file";

// The settings logged whether the file gives them or not.
constexpr array always_logged{
    data_dir_setting,
    listen_address_setting,
    listen_port_setting,
    log_level_setting,
};

// The Python node's defaults: every address, IPv6 and IPv4; port 8080; and
// lines at INFO and more severe.
constexpr auto default_listen_address = "::";
constexpr Address::Port default_listen_port = 8080;
constexpr auto default_log_level = "INFO";

// The hosts /config is served as when the settings name none, as the Python
// node's: those a browser on this machine reaches it by. It is served as the
// name this machine gives itself too, whatever they name (web::SiteChecks).
constexpr array default_config_hosts{"localhost", "127.0.0.1", "::1"};

// The files in the data directory that hold the node's key, and what the
// recorder remembers.
constexpr auto key_file_name = "node-key.pem";
constexpr auto database_file_name = "libranet.sqlite3";

// The most bits a search may need to match, as the Python node's
// TARGET_BITS: those of a SHA-256 hash.
constexpr size_t most_search_bits = 256;

// The most bits a bucket's prefix may have, as the Python node allows.
constexpr size_t most_prefix_bits = Buckets::ExpectedSizes::max_prefix_bits;

// The fewest bytes the lists served may be held to, as the Python node
// allows, and the most, as the protocol allows (HttpApi §10.6, §10.7.1).
constexpr size_t least_list_bytes = 64;
constexpr size_t most_list_bytes = std::min(NodeList::max_size, SeekList::max_size);

// How long a peer's connection may be idle before the web server, the
// Python node's, or this node's, closes it: a node's seek list must be read
// more often than that, to keep it open (web::Server::default_idle).
constexpr Milliseconds idle_timeout{60'000};

// The option of the command line that names seeds.
constexpr auto seed_option = "--seed";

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

// Throws invalid_argument, naming setting, unless hold outlasts a search,
// which lasts a retry after for each pass after the first, as the peers'
// searches last on a network whose nodes are set alike (High-Level Design
// §4.7).
void check_outlasts_searches(const char* setting, Milliseconds hold, size_t passes,
                             Milliseconds retry_after) {
    const auto longest = retry_after * static_cast<Milliseconds::rep>(passes - 1);

    if (hold <= longest) {
        throw invalid_argument(string(setting) + ": must be longer than the "
                               + to_string(longest.count()) + " ms a search may last: "
                               + search_passes_setting + " less one, times "
                               + retry_after_setting);
    }
}

// Throws invalid_argument, naming source, unless endpoint is an http URL
// naming a host, as the node dials only http (HttpApi §3.1).
void check_endpoint(const string& endpoint, const string& source) {
    const auto url = Url::parse(endpoint);

    if (!url || !url->effective_port() || "http" != Converter::lower_case(url->scheme())
        || url->host().empty()) {
        throw invalid_argument(source + ": '" + endpoint + "' is not an http endpoint");
    }
}

// The node id named, as "{algorithm}/{hash}". Throws invalid_argument,
// naming source, for what names none.
Identifier node_id_of(const string& named, const string& source) {
    auto node_id = Identifier::from_text(named);

    if (!node_id) {
        throw invalid_argument(source + ": '" + named + "' is not a node id");
    }

    return *node_id;
}

// The seed the command line names as URL[=ID].
Seed seed_of(const string& given) {
    const auto equals = given.rfind('=');
    Seed seed{given.substr(0, equals)};

    check_endpoint(seed.endpoint, seed_option);

    if (string::npos != equals) {
        seed.node_id = node_id_of(given.substr(equals + 1), seed_option);
    }

    return seed;
}

// The seeds the seed list at file names, laid out as the node list is, with
// null for a node id that is not known.
vector<Seed> seeds_in(const path& file) {
    const auto* const source = seed_file_setting;
    string contents;

    try {
        contents = FileReader(file).read_all();
    } catch (const runtime_error&) {
        throw invalid_argument(string(source) + ": cannot read " + file.string());
    }

    Json document;

    try {
        document = Json::parse(contents);
    } catch (const invalid_argument& error) {
        throw invalid_argument(string(source) + ": " + file.string()
                               + " is not JSON: " + error.what());
    }

    if (!document.is_object() || !document.has("nodes") || !document.at("nodes").is_object()) {
        throw invalid_argument(string(source) + ": " + file.string()
                               + " does not name its nodes as a node list does");
    }

    vector<Seed> seeds;

    for (const auto& [endpoint, node_id] : document.at("nodes").object()) {
        Seed seed{endpoint};

        check_endpoint(endpoint, source);

        if (!node_id.is_null()) {
            if (!node_id.is_string()) {
                throw invalid_argument(string(source) + ": the node id of '" + endpoint
                                       + "' is neither text nor null");
            }

            seed.node_id = node_id_of(node_id.string(), source);
        }

        seeds.push_back(std::move(seed));
    }

    return seeds;
}

// The seeds the command line names, then those of the seed file, if the
// settings name one.
vector<Seed> seeds_of(SettingsReader& settings, const vector<string>& given) {
    vector<Seed> seeds;

    std::transform(given.begin(), given.end(), std::back_inserter(seeds), &seed_of);

    if (settings.has(seed_file_setting)) {
        const auto file = settings.text(seed_file_setting, "");

        if (file.empty()) {
            throw invalid_argument(string(seed_file_setting) + ": must not be empty");
        }

        const auto listed = seeds_in(file);

        seeds.insert(seeds.end(), listed.begin(), listed.end());
    }

    return seeds;
}

// The settings with the web server asking fetch whether it looks for content
// it does not hold.
Service::Settings looking_with(Service::Settings settings, const Fetch& fetch) {
    settings.is_held_off = [&fetch](const Identifier& identifier) {
        return fetch.is_held_off(identifier);
    };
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

// The log level the settings give, set for the log before the node makes
// anything, so that what its parts log as they are made is shown.
Logger::Level applied_log_level(SettingsReader& settings) {
    const auto level = log_level(settings);

    Logger::reset_levels(level);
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
            settings.whole(listen_port_setting, default_listen_port, 0)};
}

// The port /config listens on, from 0, for a port the system picks, to
// 65535, but never main_port itself; or none, for /config to take the first
// port free above main_port, which must then leave one, as the Python node
// asks.
optional<Address::Port> config_port(SettingsReader& settings, Address::Port main_port) {
    constexpr auto step = config::Service::port_step;
    const auto max_port = numeric_limits<Address::Port>::max();
    const auto given = settings.whole_given(config_port_setting, 0, max_port);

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

// The hosts /config is served as, as shell-style patterns: the list the
// settings give, which may be empty, or the Python node's when they give
// none.
vector<string> config_hosts(SettingsReader& settings) {
    auto hosts = settings.list(config_hosts_setting,
                               {default_config_hosts.begin(), default_config_hosts.end()});
    const auto holds_nul = [](const string& host) { return string::npos != host.find('\0'); };

    // Turned down here, as config::Guard would only once the node's other
    // parts are made.
    if (any_of(hosts.begin(), hosts.end(), holds_nul)) {
        throw invalid_argument(string(config_hosts_setting) + ": a host must not hold a NUL");
    }

    return hosts;
}

// How long a client is asked to wait: whole seconds, as Retry-After carries
// them (HttpApi §5.2).
Milliseconds retry_after(SettingsReader& settings, Milliseconds fallback) {
    const auto fallback_seconds =
        std::chrono::duration_cast<std::chrono::seconds>(fallback).count();

    return std::chrono::seconds(settings.whole(retry_after_setting, fallback_seconds, 0,
                                               SettingsReader::most_seconds));
}

// How old a signature may be.
MessageVerifier::Window window_settings(SettingsReader& settings) {
    MessageVerifier::Window window;

    window.max_age = settings.seconds("identity.signature_max_age_seconds", window.max_age);
    window.clock_skew = settings.seconds("identity.signature_clock_skew_seconds",
                                         window.clock_skew, Zero::Allowed);
    return window;
}

// How the web server answers, and what it holds and takes.
Service::Settings service_settings(SettingsReader& settings) {
    Service::Settings service;

    service.retry_after = retry_after(settings, service.retry_after);
    service.search_min_bits =
        settings.whole("storage.search_min_bits", service.search_min_bits, 0, most_search_bits);
    service.search_cache_ttl =
        settings.seconds("storage.search_cache_ttl_seconds", service.search_cache_ttl);
    service.window = window_settings(settings);
    service.provisional_trust_attempts =
        settings.whole("identity.provisional_trust_attempts", service.provisional_trust_attempts,
                       2);
    service.list_bytes =
        settings.whole("storage.max_decompressed_list_bytes", service.list_bytes, 1);
    // The Python node's limit on a bundle once decompressed: this node holds
    // all the content it is sent to it.
    service.content_bytes =
        settings.whole("storage.max_decompressed_bundle_bytes", service.content_bytes, 1);
    service.app_wait =
        settings.seconds("network.app_wait_seconds", service.app_wait, Zero::Allowed);
    service.read_ahead_parts =
        settings.whole("network.read_ahead_parts", service.read_ahead_parts, 0);
    service.cached_bundles =
        settings.whole("storage.max_cached_bundles", service.cached_bundles, 1);
    service.object_bytes =
        settings.whole("storage.max_object_bytes", service.object_bytes, 1,
                       DataHandler::max_body_bytes);
    service.served_list_bytes =
        settings.whole("stats.max_list_bytes", service.served_list_bytes, least_list_bytes,
                       most_list_bytes);
    service.application_store_bytes =
        settings.whole("storage.max_application_store_bytes", service.application_store_bytes, 1);
    // A page changes its application's store as /config is served.
    service.hosts = config_hosts(settings);
    return service;
}

// The searches of the peers for content, waiting and holding as much as
// service does.
Fetch::Settings fetch_settings(SettingsReader& settings, const Service::Settings& service) {
    Fetch::Settings fetch;

    fetch.retry_after = service.retry_after;
    fetch.passes = settings.whole(search_passes_setting, fetch.passes, 2);
    fetch.failed_search_hold = settings.seconds(failed_hold_setting, fetch.failed_search_hold);
    fetch.content_bytes = service.content_bytes;
    check_outlasts_searches(failed_hold_setting, fetch.failed_search_hold, fetch.passes,
                            fetch.retry_after);
    return fetch;
}

// The searches of the peers for prefixes, in as many passes, as far apart, as
// fetch makes for content.
Seeker::Settings seeker_settings(SettingsReader& settings, const Service::Settings& service,
                                 const Fetch::Settings& fetch) {
    Seeker::Settings seeker;
    auto& search = seeker.search;

    search.passes = fetch.passes;
    search.pass_interval = fetch.retry_after;
    search.relays = settings.whole("peers.search_relays", search.relays, 0);
    search.hold = settings.seconds(broadcast_hold_setting, search.hold);
    search.list_bytes = service.list_bytes;
    seeker.workers = settings.whole("peers.search_workers", seeker.workers, 1);
    check_outlasts_searches(broadcast_hold_setting, search.hold, search.passes,
                            search.pass_interval);
    return seeker;
}

// How many nodes the node connects to, and the buckets they are spread over.
Buckets::ExpectedSizes bucket_settings(SettingsReader& settings) {
    Buckets::ExpectedSizes sizes;

    sizes.min_primary_connections =
        settings.whole(min_outgoing_setting, sizes.min_primary_connections, 1);
    sizes.primary_prefix_bits =
        settings.whole("peers.bucket_prefix_bits", sizes.primary_prefix_bits, 1, most_prefix_bits);
    sizes.min_secondary_connections =
        settings.whole(min_neighborhood_setting, sizes.min_secondary_connections, 0);
    sizes.secondary_prefix_bits =
        settings.whole("peers.neighborhood_prefix_bits", sizes.secondary_prefix_bits, 1,
                       most_prefix_bits);
    check_buckets(min_outgoing_setting, sizes.min_primary_connections, sizes.primary_prefix_bits);
    check_buckets(min_neighborhood_setting, sizes.min_secondary_connections,
                  sizes.secondary_prefix_bits);
    return sizes;
}

// What the node does with the seek lists of the nodes it connects to.
SeekFulfiller::Settings fulfiller_settings(SettingsReader& settings,
                                           const Service::Settings& service) {
    SeekFulfiller::Settings fulfiller;

    fulfiller.refresh = settings.seconds(seek_refresh_setting, fulfiller.refresh);
    fulfiller.search_min_bits = service.search_min_bits;
    fulfiller.pipeline_depth = settings.whole("peers.pipeline_depth", fulfiller.pipeline_depth, 1);
    fulfiller.list_bytes = service.list_bytes;

    if (fulfiller.refresh >= idle_timeout) {
        throw invalid_argument(string(seek_refresh_setting) + ": must be less than the "
                               + to_string(std::chrono::duration_cast<std::chrono::seconds>(
                                               idle_timeout)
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
    connections.limits.connect_timeout =
        settings.seconds("peers.connect_timeout_seconds", connections.limits.connect_timeout);
    connections.limits.request_timeout =
        settings.seconds("peers.request_timeout_seconds", connections.limits.request_timeout);
    connections.limits.answer.body_bytes = service.object_bytes;
    connections.content_bytes = service.content_bytes;
    connections.rests.retry_delay =
        settings.seconds("peers.retry_delay_seconds", connections.rests.retry_delay);
    connections.rests.turned_away_rest =
        settings.seconds("peers.turned_away_rest_seconds", connections.rests.turned_away_rest);
    connections.seeds = seeds_of(settings, seeds);
    connections.fulfiller = fulfiller_settings(settings, service);
    return connections;
}

Evictor::Settings evictor_settings(SettingsReader& settings) {
    Evictor::Settings evictor;

    evictor.max_storage_bytes = settings.whole_given("storage.max_storage_bytes", 0);
    evictor.min_free_bytes = settings.whole("storage.min_free_bytes", evictor.min_free_bytes, 0);
    evictor.max_hand_offs = settings.whole("storage.max_hand_offs", evictor.max_hand_offs, 1);
    evictor.stored_grace =
        settings.seconds("storage.stored_grace_seconds", evictor.stored_grace, Zero::Allowed);
    evictor.candidates_timeout =
        settings.seconds("storage.candidates_timeout_seconds", evictor.candidates_timeout);
    return evictor;
}

Recorder::Settings recorder_settings(SettingsReader& settings) {
    Recorder::Settings recorder;

    recorder.derive_interval =
        settings.seconds("stats.derive_interval_seconds", recorder.derive_interval);
    recorder.seek_entry_ttl =
        settings.seconds("stats.seek_entry_ttl_seconds", recorder.seek_entry_ttl);
    recorder.max_candidates =
        settings.whole("storage.max_candidates", recorder.max_candidates, 1);
    recorder.limits.max_address_failures =
        settings.whole("stats.max_address_failures", recorder.limits.max_address_failures, 1);
    recorder.limits.max_node_failures =
        settings.whole("stats.max_node_failures", recorder.limits.max_node_failures, 1);
    return recorder;
}

// How /config is served: on port and as hosts, dialing as connections do,
// and with its application read as service reads the others.
config::Service::Settings config_settings(optional<Address::Port> port, vector<string> hosts,
                                          const Connections::Settings& connections,
                                          const Service::Settings& service) {
    config::Service::Settings settings;

    settings.port = port;
    settings.hosts = std::move(hosts);
    settings.dial_limits = connections.limits;
    settings.bundle_limits.bundle_bytes = service.content_bytes;
    settings.bundle_limits.cached_bundles = service.cached_bundles;
    settings.parts.part_wait_ms = service.app_wait;
    settings.parts.retry_after_ms = service.retry_after;
    settings.parts.read_ahead_parts = service.read_ahead_parts;
    settings.parts.part_bytes = service.content_bytes;
    return settings;
}

// The data directory's cas/, where content is stored, and incoming/, made if
// they are not there, with each directory in incoming/ read too.
Manager::Ptr lay_out(const path& directory) {
    const auto cas = directory / "cas";
    const auto incoming = directory / "incoming";
    auto store = Manager::create();

    create_directories(cas);
    create_directories(incoming);
    store->add(cas);
    store->scan(incoming);
    return store;
}

// What kept holds, and then what the node ships, which nothing is put among.
Manager::Ptr with_shipped(const IDataSource::Ptr& kept, const Shipped& shipped) {
    auto store = Manager::create();

    store->add(kept);
    store->add(shipped.source());
    return store;
}

// Each setting the file gives that the node uses, but for those logged
// whether it gives them or not; and each it does not use, as a mistyped name
// would be.
void log_given(const SettingsReader& settings) {
    for (const auto& name : settings.names()) {
        if (!settings.is_used(name)) {
            lWarn << "Setting not used:" << name;
        } else if (find(always_logged.begin(), always_logged.end(), name)
                   == always_logged.end()) {
            lInfo << name << "=" << settings.as_given(name);
        }
    }
}

// SIGINT and SIGTERM, held back from the thread that makes this, and from
// each thread it then starts, until this is destroyed, for wait() to take.
class StopSignals {
public:
    StopSignals();
    ~StopSignals();

    // Waits for one of them, and says which.
    [[nodiscard]] string_view wait() const;

    StopSignals(const StopSignals&) = delete;
    StopSignals& operator=(const StopSignals&) = delete;
    StopSignals(StopSignals&&) = delete;
    StopSignals& operator=(StopSignals&&) = delete;

private:
    sigset_t m_signals{};
    sigset_t m_previous{};
};

StopSignals::StopSignals() {
    (void)sigemptyset(&m_signals);
    (void)sigaddset(&m_signals, SIGINT);
    (void)sigaddset(&m_signals, SIGTERM);

    if (const auto error = pthread_sigmask(SIG_BLOCK, &m_signals, &m_previous); 0 != error) {
        throw system_error(error, generic_category(), "pthread_sigmask");
    }
}

StopSignals::~StopSignals() {
    // A stop signal sent again while the node stopped is taken now, as it
    // would have been without this.
    (void)pthread_sigmask(SIG_SETMASK, &m_previous, nullptr);
}

string_view StopSignals::wait() const {
    int taken = 0;
    int error = 0;

    do {
        error = sigwait(&m_signals, &taken);
    } while (EINTR == error);

    if (0 != error) {
        throw system_error(error, generic_category(), "sigwait");
    }

    return SIGINT == taken ? "SIGINT" : "SIGTERM";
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

Node::Node(SettingsReader settings, const vector<string>& seeds)
    : m_log_level(applied_log_level(settings))
    , m_data_dir(data_dir(settings))
    , m_listen_address(listen_address(settings))
    , m_config_port(config_port(settings, m_listen_address.port()))
    , m_config_hosts(config_hosts(settings))
    , m_settings(_settings_of(settings, seeds))
    , m_kept(lay_out(m_data_dir))
    , m_store(with_shipped(m_kept, m_shipped))
    , m_identity(m_data_dir / key_file_name, *m_store)
    , m_fetch(m_store, sessions_of(m_connections), m_settings.fetch)
    , m_registry(m_shipped.bundles())
    , m_service(m_listen_address, m_store, m_identity, m_registry, m_data_dir,
                looking_with(m_settings.service, m_fetch))
    , m_connections(m_identity, m_service.own_endpoints(), m_store,
                    MessageVerifier(make_shared<KnownKeys>(m_store), m_settings.service.window),
                    m_settings.connections)
    , m_config(m_identity, m_registry, m_store, m_data_dir,
               Address(m_listen_address.host(), m_service.local_address().port()),
               m_service.own_endpoints(),
               config_settings(m_config_port, m_config_hosts, m_settings.connections,
                               m_settings.service))
    , m_seeker(m_fetch, sessions_of(m_connections), m_settings.seeker)
    , m_pusher(m_store, sessions_of(m_connections),
               m_settings.connections.fulfiller.pipeline_depth)
    , m_hand_off(m_store, sessions_of(m_connections))
    , m_evictor(m_identity.id(), m_kept,
                Evictor::Peers{
                    [this](const Identifier& identifier) {
                        return m_hand_off.hand_off(identifier);
                    },
                    [this] { return m_connections.connected_ids(); },
                },
                Evictor::free_space_in(m_data_dir), m_settings.evictor)
    , m_recorder(m_data_dir / database_file_name, m_identity.id(), m_service.own_endpoints(),
                 m_settings.recorder) {
    m_service.set_config_port(m_config.local_address().port());
    lInfo << data_dir_setting << "=" << m_data_dir.string();
    lInfo << listen_address_setting << "=" << m_listen_address.host();
    lInfo << listen_port_setting << "=" << m_listen_address.port();
    lInfo << log_level_setting << "=" << settings.text(log_level_setting, default_log_level);
    log_given(settings);
    lInfo << "Seeds:" << m_settings.connections.seeds.size();
    lInfo << "Node id:" << m_identity.id().to_string();
    lInfo << "Listening on" << local_address().to_string();
}

const Address& Node::local_address() const noexcept {
    return m_service.local_address();
}

Node::PartSettings Node::_settings_of(SettingsReader& settings, const vector<string>& seeds) {
    PartSettings parts;

    parts.service = service_settings(settings);
    parts.fetch = fetch_settings(settings, parts.service);
    parts.seeker = seeker_settings(settings, parts.service, parts.fetch);
    parts.connections = connections_settings(settings, parts.service, seeds);
    parts.evictor = evictor_settings(settings);
    parts.recorder = recorder_settings(settings);
    return parts;
}

} // namespace node
