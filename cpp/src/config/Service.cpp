#include "Service.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "ApplicationsHandler.hpp"
#include "BackupHandler.hpp"
#include "BackupJobHandler.hpp"
#include "BackupReports.hpp"
#include "ConnectHandler.hpp"
#include "Credential.hpp"
#include "Guard.hpp"
#include "NodeHandler.hpp"
#include "NotOffered.hpp"
#include "app/Handler.hpp"
#include "app/Registry.hpp"
#include "http/ApiPaths.hpp"
#include "http/HeaderNames.hpp"
#include "http/MediaTypes.hpp"
#include "http/Methods.hpp"
#include "http/Problem.hpp"
#include "http/Request.hpp"
#include "http/Response.hpp"
#include "http/ResponseCode.hpp"
#include "identity/MessageSigner.hpp"
#include "identity/NodeIdentity.hpp"
#include "logger/Logger.hpp"
#include "net/Address.hpp"
#include "storage/IDataSource.hpp"
#include "types/Json.hpp"
#include "web/ConnectionInfo.hpp"
#include "web/Server.hpp"
#include "web/ServerThread.hpp"

using app::Handler;
using app::Registry;
using config::ApplicationsHandler;
using config::BackupHandler;
using config::BackupJobHandler;
using config::BackupReports;
using config::ConnectHandler;
using config::Credential;
using config::Guard;
using config::NodeHandler;
using config::NotOffered;
using config::Service;
using http::config_api_path;
using http::config_listen_host;
using http::config_path;
using http::content_security_policy_header;
using http::delete_method;
using http::get_method;
using http::json_content_type;
using http::patch_method;
using http::post_method;
using http::Problem;
using http::Request;
using http::Response;
using http::ResponseCode;
using identity::MessageSigner;
using identity::NodeIdentity;
using net::Address;
using std::array;
using std::errc;
using std::error_code;
using std::invalid_argument;
using std::make_error_code;
using std::optional;
using std::string;
using std::string_view;
using std::system_error;
using std::to_string;
using std::uint32_t;
using std::vector;
using storage::IDataSource;
using types::Json;
using web::ConnectionInfo;
using web::Server;
using web::ServerThread;

namespace {

using Port = Address::Port;
using Status = ResponseCode::Status;

// The highest port there is.
constexpr uint32_t highest_port = 65'535;

// Where the handler of every path outside the others is registered: the
// server's own answer to such a path is not behind the guard.
constexpr string_view every_path = "/";

// An endpoint /config serves, as GET /config/api names it.
struct Endpoint {
    string_view method;
    string_view path;
    string_view description;
};

// Each endpoint /config serves.
constexpr array endpoints{
    Endpoint{get_method, config_api_path, "The endpoints /config serves, and what each does"},
    Endpoint{get_method, NodeHandler::path, "What this node is and where it listens"},
    Endpoint{post_method, ConnectHandler::path, "Connect to a node at an address"},
    Endpoint{get_method, ApplicationsHandler::path, "Registered applications"},
    Endpoint{post_method, ApplicationsHandler::path, "Register an application"},
    Endpoint{patch_method, ApplicationsHandler::application_path, "Trust an application, or not"},
    Endpoint{delete_method, ApplicationsHandler::application_path, "Remove an application"},
    Endpoint{get_method, BackupHandler::builds_path, "Requested builds"},
    Endpoint{post_method, BackupHandler::builds_path, "Build a directory into a bundle"},
    Endpoint{get_method, BackupHandler::exports_path, "Requested exports"},
    Endpoint{post_method, BackupHandler::exports_path, "Export a bundle as an archive"},
    Endpoint{get_method, BackupHandler::restores_path, "Requested restores"},
    Endpoint{post_method, BackupHandler::restores_path, "Restore a backup bundle"},
    Endpoint{get_method, BackupHandler::jobs_path, "Configured backup jobs"},
    Endpoint{post_method, BackupHandler::jobs_path, "Configure a backup job"},
    Endpoint{delete_method, BackupJobHandler::job_path, "Remove a backup job"},
    Endpoint{post_method, BackupJobHandler::run_path, "Back up a job now"},
};

// The ports /config may listen on, in the order they are tried: port alone
// when it is named, and otherwise each port_step above main_port, up to the
// highest port. Throws invalid_argument when that leaves none.
vector<Port> ports_to_try(Port main_port, optional<Port> port) {
    if (port) {
        return {*port};
    }

    vector<Port> ports;

    for (uint32_t next = uint32_t{main_port} + Service::port_step; next <= highest_port;
         next += Service::port_step) {
        ports.push_back(static_cast<Port>(next));
    }

    if (ports.empty()) {
        throw invalid_argument("The main port, " + to_string(main_port) + ", leaves no port "
                               + to_string(Service::port_step)
                               + " above it for /config, so its port must be named");
    }

    return ports;
}

// Whether error says that a port is taken, or that this process may not
// listen on it, so that the next may be tried.
bool is_taken(const system_error& error) {
    return errc::address_in_use == error.code() || errc::permission_denied == error.code();
}

// A server at config_listen_host on the first of ports it can listen on.
// Throws system_error when it can listen on none, or cannot listen for any
// other reason than a port taken.
ServerThread first_free(const vector<Port>& ports) {
    error_code last_error = make_error_code(errc::address_in_use);

    for (const auto port : ports) {
        try {
            return ServerThread("/config web server", Address(config_listen_host, port));
        } catch (const system_error& error) {
            if (!is_taken(error)) {
                throw;
            }

            lWarn << "Cannot listen for /config on port" << port
                  << "so the next is tried:" << error.what();
            last_error = error.code();
        }
    }

    throw system_error(last_error, "None of the " + to_string(ports.size())
                                       + " ports tried for /config at "
                                       + string(config_listen_host) + " can be listened on");
}

// What GET /config/api answers: each endpoint, with its method and what it
// does.
string index_of_endpoints() {
    Json::Array listed;

    for (const auto& endpoint : endpoints) {
        listed.emplace_back(Json::Object{
            {"method", Json(endpoint.method)},
            {"path", Json(endpoint.path)},
            {"description", Json(endpoint.description)},
        });
    }

    return Json(Json::Object{{"endpoints", Json(std::move(listed))}}).to_string();
}

// Answers request, for /config/api or a path beneath it, with index, the
// endpoints /config serves, for a GET of /config/api itself.
void answer_index(const string& index, const Request& request, Response& response) {
    if (!Problem::accept_or_answer(config_api_path, request, get_method, response)) {
        return;
    }

    response.answer(Status::Ok, json_content_type, index);
}

// handler, behind guard, with every answer signed by signer, the guard's
// own among them.
Server::RequestHandler guarded(const Guard& guard, const MessageSigner& signer,
                               Server::RequestHandler handler) {
    return [signer, handler = guard.in_front_of(std::move(handler))](
               const Request& request, Response& response, ConnectionInfo& connection) {
        handler(request, response, connection);
        signer.sign_answer(request, response);
    };
}

// Has server answer for the node's backup work, from what reports last had of
// it. A client asking before the first report is told to ask again after
// retry_after_ms.
void register_backup_handlers(ServerThread& server, const Guard& guard,
                              const MessageSigner& signer, const BackupReports& reports,
                              BackupHandler::Milliseconds retry_after_ms) {
    server.register_handler(
        BackupHandler::builds_path,
        guarded(guard, signer, BackupHandler::for_builds(reports, retry_after_ms)));
    server.register_handler(
        BackupHandler::exports_path,
        guarded(guard, signer, BackupHandler::for_exports(reports, retry_after_ms)));
    server.register_handler(
        BackupHandler::restores_path,
        guarded(guard, signer, BackupHandler::for_restores(reports, retry_after_ms)));
    server.register_handler(
        BackupHandler::jobs_path,
        guarded(guard, signer, BackupHandler::for_jobs(reports, retry_after_ms)));
    server.register_handler(BackupJobHandler::path,
                            guarded(guard, signer, BackupJobHandler(reports)));
}

} // namespace

namespace config {

Service::Service(const NodeIdentity& identity, Registry& registry,
                 const IDataSource::Ptr& store, const std::filesystem::path& data_dir,
                 const Address& main_address, const vector<string>& own_endpoints,
                 Settings settings)
    : m_dial_outcomes(settings.dial_limits, settings.dial_report_time_ms)
    , m_application_handler(registry, store, m_arrivals, settings.bundle_limits,
                            settings.part_settings,
                            Handler::Serves::Config)
    , m_server(first_free(ports_to_try(main_address.port(), settings.port)))
    , m_local_address(m_server.local_address()) {
    const Guard guard{Credential(data_dir), std::move(settings.hosts)};
    const MessageSigner signer(identity);

    m_server.register_handler(every_path,
                              guarded(guard, signer,
                                      [](const Request&, Response& response, ConnectionInfo&) {
        Problem::answer_not_found(response);
    }));
    m_server.register_handler(config_path,
                              guarded(guard, signer,
                                      [this](const Request& request, Response& response,
                                             ConnectionInfo& connection) {
        m_application_handler(request, response, connection);
    }));
    m_server.register_handler(config_api_path,
                              guarded(guard, signer,
                                      [index = index_of_endpoints()](const Request& request,
                                                                     Response& response,
                                                                     ConnectionInfo&) {
        answer_index(index, request, response);
    }));
    m_server.register_handler(
        NodeHandler::path,
        guarded(guard, signer, NodeHandler(identity.id(), main_address, own_endpoints)));
    m_server.register_handler(ConnectHandler::path,
                              guarded(guard, signer, ConnectHandler(m_dial_outcomes)));
    m_server.register_handler(ApplicationsHandler::path,
                              guarded(guard, signer, ApplicationsHandler(registry)));
    register_backup_handlers(m_server, guard, signer, m_backup_reports,
                             settings.part_settings.retry_after_ms);

    for (const auto& feature : NotOffered::features) {
        m_server.register_handler(feature.path, guarded(guard, signer, NotOffered(feature)));
    }

    // The answers the server sends by itself, which the guard never sees,
    // carry the policy too.
    m_server.set_header_on_every_answer(string(content_security_policy_header),
                                        string(Guard::content_security_policy));

    lInfo << "/config is at http://" + string(config_listen_host) + ":"
                 + to_string(m_local_address.port()) + string(config_path) + "/";
    m_server.start();
}

Service::~Service() {
    // A request waiting on a dial, or for the application's bundle, would
    // keep its connection's thread as long as either may take, so each is
    // let go first.
    m_dial_outcomes.stop();
    m_arrivals.stop();
    m_server.stop();
}

const Address& Service::local_address() const noexcept {
    return m_local_address;
}

} // namespace config
