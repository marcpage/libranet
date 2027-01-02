#include "Service.hpp"

#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "NodesHandler.hpp"
#include "SeekHandler.hpp"
#include "SignatureGuard.hpp"
#include "app/OwnPages.hpp"
#include "app/Registry.hpp"
#include "bundle/FileReader.hpp"
#include "bundle/Reader.hpp"
#include "http/ApiPaths.hpp"
#include "http/HeaderNames.hpp"
#include "http/Headers.hpp"
#include "http/Methods.hpp"
#include "http/Problem.hpp"
#include "http/Request.hpp"
#include "http/Response.hpp"
#include "http/ResponseCode.hpp"
#include "identity/KnownKeys.hpp"
#include "identity/MessageSigner.hpp"
#include "identity/MessageVerifier.hpp"
#include "identity/NodeIdentity.hpp"
#include "logger/Logger.hpp"
#include "msg/IMessage.hpp"
#include "msg/Message.hpp"
#include "net/Address.hpp"
#include "stats/Recorder.hpp"
#include "storage/AnnouncingStore.hpp"
#include "storage/HashPrefix.hpp"
#include "storage/IDataSource.hpp"
#include "storage/SearchAnswered.hpp"
#include "storage/SearchAnswers.hpp"
#include "types/Check.hpp"
#include "web/ConnectionInfo.hpp"
#include "web/Server.hpp"
#include "web/ServerThread.hpp"

using api::NodesHandler;
using api::SeekHandler;
using api::Service;
using api::SignatureGuard;
using app::OwnPages;
using app::Registry;
using bundle::FileReader;
using bundle::Reader;
using http::applications_path;
using http::bundles_path;
using http::client_path;
using http::config_api_path;
using http::config_listen_host;
using http::config_path;
using http::get_method;
using http::location_header;
using http::nodes_path;
using http::Problem;
using http::Request;
using http::Response;
using http::ResponseCode;
using http::search_path_prefix;
using http::seek_path;
using http::signed_path_prefix;
using http::store_path_prefix;
using identity::KnownKeys;
using identity::MessageSigner;
using identity::MessageVerifier;
using identity::NodeIdentity;
using msg::IMessage;
using msg::Message;
using msg::value_of;
using net::Address;
using stats::Recorder;
using std::make_shared;
using std::shared_ptr;
using std::string;
using std::string_view;
using std::to_string;
using std::vector;
using std::filesystem::path;
using storage::AnnouncingStore;
using storage::HashPrefix;
using storage::IDataSource;
using storage::SearchAnswered;
using storage::SearchAnswers;
using types::Check;
using web::ConnectionInfo;
using web::Server;
using web::ServerThread;

// The thread keeping the lists takes these events, which stats::Recorder,
// SearchHandler, and peer::PeerSearch post from other files, so nothing here
// would make their messages' virtual to_string(), which value_of() casts to.
template class msg::Message<Recorder::NodesUpdated>;
template class msg::Message<Recorder::SeekUpdated>;
template class msg::Message<SearchAnswered>;

namespace {

using NodesUpdated = Recorder::NodesUpdated;
using SeekUpdated = Recorder::SeekUpdated;
using Status = ResponseCode::Status;

// Where the data handler is registered with the server: it takes what is
// beneath it that the other handlers do not.
constexpr string_view data_path = "/data";

// Where the applications' handler is: it takes each path that no other
// handler does, and finds none beneath a reserved name (HttpApi §2).
constexpr string_view root_path = "/";

// The answers to searches of what store holds, kept as settings says.
// Throws invalid_argument for a search_cache_ttl_ms that is not more than
// zero.
shared_ptr<SearchAnswers> answers_of(const IDataSource::Ptr& store,
                                     const Service::Settings& settings) {
    return make_shared<SearchAnswers>(
        [store](const HashPrefix& prefix) { return store->starting_with(prefix); },
        settings.search_min_bits, settings.search_cache_ttl_ms, &SearchAnswers::Clock::now,
        settings.max_search_results);
}

// How bundles are read, as settings says.
Reader::Limits bundle_limits_of(const Service::Settings& settings) {
    Reader::Limits limits;

    limits.max_bundle_bytes = settings.max_decompressed_content_bytes;
    limits.max_cached_bundles = settings.max_cached_bundles;
    return limits;
}

// How the files in bundles are read, as settings says.
FileReader::Settings part_settings_of(const Service::Settings& settings) {
    FileReader::Settings part_settings;

    part_settings.part_wait_ms = settings.app_wait_ms;
    part_settings.retry_after_ms = settings.retry_after_ms;
    part_settings.read_ahead_parts = settings.read_ahead_parts;
    part_settings.max_part_bytes = settings.max_decompressed_content_bytes;
    return part_settings;
}

// The limits of the web server, as settings says.
Server::Limits limits_of(const Service::Settings& settings) {
    Server::Limits limits;

    limits.max_connections = settings.max_connections;
    limits.idle_timeout_ms = settings.idle_timeout_ms;
    limits.max_connections_per_address = settings.max_connections_per_address;
    limits.head_timeout_ms = settings.head_timeout_ms;
    limits.min_bytes_per_second = settings.min_bytes_per_second;
    limits.slow_grace_ms = settings.slow_grace_ms;
    limits.max_head_bytes = settings.max_head_bytes;
    limits.max_body_bytes = settings.max_object_bytes;
    return limits;
}

// The endpoints the node names itself by in its node list, with no external
// address or port set: localhost, meaning the address its list comes from,
// at the port it listens on (HttpApi §10.1).
vector<string> endpoints_at(const Address& local_address) {
    return {"http://localhost:" + to_string(local_address.port())};
}

// Registers handler at path with server, with guard in front of it.
void register_guarded(ServerThread& server, SignatureGuard& guard, string_view path,
                      const Server::RequestHandler& handler) {
    server.register_handler(path, guard.in_front_of(handler));
}

// Where request's target is on config_port, at the host its Host header
// names, or at the address /config listens at when it names none.
string config_location(const Request& request, Address::Port config_port) {
    auto host = request.host();

    if (host.empty()) {
        host = config_listen_host;
    }

    if (string::npos != host.find(':')) {
        host = "[" + host + "]";
    }

    return "http://" + host + ":" + to_string(config_port) + string(request.uri());
}

// Answers request, for a path beneath /config, on the main port. Once /config
// is served on config_port, a GET of one of its pages is sent there, so that
// an address typed or bookmarked before it moved still reaches it, and
// anything else is told where it is. With config_port 0, nothing is served
// there. No credential is asked for or looked at: a browser that sent one to
// this port would send it with every request to it (HttpApi §2.3).
void answer_moved_config(Address::Port config_port, const Request& request, Response& response) {
    if (0 == config_port) {
        Problem::answer_not_found(response);
        return;
    }

    const auto location = config_location(request, config_port);

    if (get_method == request.method() && !request.is_at_or_beneath(config_api_path)) {
        response.set_status_code(Status::Found);
        response.headers().set(location_header, location);
        return;
    }

    Problem(Status::NotFound,
            "/config is served on port " + to_string(config_port) + ", at " + location)
        .answer(response);
}

// Has the handler that serves the list message carries keep it.
void hand_over_list(NodesHandler& nodes_handler, SeekHandler& seek_handler, SearchAnswers& answers,
                    const IMessage::Ptr& message) {
    if (const auto* const nodes = value_of<NodesUpdated>(message)) {
        nodes_handler.set_list(nodes->nodes);
    } else if (const auto* const seek = value_of<SeekUpdated>(message)) {
        seek_handler.set_list(seek->seek_list);
    } else if (const auto* const answered = value_of<SearchAnswered>(message)) {
        answers.add(answered->prefix, answered->results);
    } else {
        lWarn << "Not a list the web server serves:" << message->to_string();
    }
}

} // namespace

namespace api {

Service::Service(const NodeIdentity& identity, const Registry& registry,
                 const IDataSource::Ptr& store, const path& data_dir, const Address& address,
                 Settings settings)
    : m_application_handler(registry, store, m_arrivals, bundle_limits_of(settings),
                            part_settings_of(settings))
    , m_bundle_read_handler(store, m_arrivals, bundle_limits_of(settings),
                            part_settings_of(settings))
    , m_data_handler(store, settings.max_decompressed_content_bytes, settings.retry_after_ms,
                     std::move(settings.is_held_off), settings.max_object_bytes,
                     [this](const Request& request, Response& response,
                            ConnectionInfo& connection) {
                         m_bundle_read_handler(request, response, connection);
                     },
                     std::move(settings.is_departing))
    , m_seek_handler(settings.max_decompressed_list_bytes, settings.max_served_list_bytes)
    , m_answers(answers_of(store, settings))
    , m_search_handler(m_answers, settings.max_decompressed_list_bytes)
    , m_signed_handler(store, m_arrivals, settings.max_decompressed_content_bytes,
                       part_settings_of(settings))
    , m_applications_handler(registry)
    , m_client_handler(OwnPages(registry))
    , m_application_store(data_dir, settings.max_application_store_bytes)
    , m_store_handler(m_application_store, OwnPages(registry), settings.hosts)
    , m_bundles_handler(make_shared<AnnouncingStore>(store, identity.id()),
                        settings.max_object_bytes, OwnPages(registry),
                        std::move(settings.hosts))
    , m_guard(MessageVerifier(make_shared<KnownKeys>(store), settings.window),
              MessageSigner(identity), settings.provisional_trust_attempts,
              settings.max_tracked_signers)
    , m_signer(identity)
    , m_server("web server", address, limits_of(settings))
    , m_local_address(m_server.local_address())
    , m_own_endpoints(endpoints_at(m_local_address))
    , m_nodes_handler(identity.id(), m_own_endpoints, settings.max_decompressed_list_bytes,
                      settings.max_served_list_bytes)
    , m_lists(vector<string>{NodesUpdated::name, SeekUpdated::name, SearchAnswered::name},
              [this](const IMessage::Ptr& message) {
                  hand_over_list(m_nodes_handler, m_seek_handler, *m_answers, message);
              }) {
    register_guarded(m_server, m_guard, data_path,
                     [this](const Request& request, Response& response,
                            ConnectionInfo& connection) {
        m_data_handler(request, response, connection);
    });
    register_guarded(m_server, m_guard, nodes_path,
                     [this](const Request& request, Response& response,
                            ConnectionInfo& connection) {
        m_nodes_handler(request, response, connection);
    });
    register_guarded(m_server, m_guard, seek_path,
                     [this](const Request& request, Response& response,
                            ConnectionInfo& connection) {
        m_seek_handler(request, response, connection);
    });
    register_guarded(m_server, m_guard, search_path_prefix,
                     [this](const Request& request, Response& response,
                            ConnectionInfo& connection) {
        m_search_handler(request, response, connection);
    });
    register_guarded(m_server, m_guard, signed_path_prefix,
                     [this](const Request& request, Response& response,
                            ConnectionInfo& connection) {
        m_signed_handler(request, response, connection);
    });
    register_guarded(m_server, m_guard, applications_path,
                     [this](const Request& request, Response& response,
                            ConnectionInfo& connection) {
        m_applications_handler(request, response, connection);
    });
    register_guarded(m_server, m_guard, client_path,
                     [this](const Request& request, Response& response,
                            ConnectionInfo& connection) {
        m_client_handler(request, response, connection);
    });
    // Not behind m_guard: only the node's own pages use a store, and a browser
    // signs nothing.
    m_server.register_handler(store_path_prefix,
                              [this](const Request& request, Response& response,
                                     ConnectionInfo& connection) {
        m_store_handler(request, response, connection);
        m_signer.sign_answer(request, response);
    });
    // Not behind m_guard either, for the same reason.
    const auto make_bundle = [this](const Request& request, Response& response,
                                    ConnectionInfo& connection) {
        m_bundles_handler(request, response, connection);
        m_signer.sign_answer(request, response);
    };
    m_server.register_handler(bundles_path, make_bundle, settings.max_bundles_request_bytes);
    // Not behind m_guard: anything beneath /config is answered so, whatever
    // signature it carries, or none.
    m_server.register_handler(config_path,
                              [this](const Request& request, Response& response,
                                     ConnectionInfo& /*connection*/) {
        answer_moved_config(m_config_port.load(), request, response);
        m_signer.sign_answer(request, response);
    });
    register_guarded(m_server, m_guard, root_path,
                     [this](const Request& request, Response& response,
                            ConnectionInfo& connection) {
        m_application_handler(request, response, connection);
    });
    m_server.start(settings.backlog);
}

Service::~Service() {
    // So that no request is left waiting for content, holding up the server's
    // end.
    m_arrivals.stop();
    // Before any member goes, as its handlers use those made after it.
    m_server.stop();
}

const Address& Service::local_address() const noexcept {
    return m_local_address;
}

const vector<string>& Service::own_endpoints() const noexcept {
    return m_own_endpoints;
}

void Service::set_config_port(Address::Port new_config_port) {
    m_config_port = Check::positive(new_config_port, "/config's port");
}

} // namespace api
