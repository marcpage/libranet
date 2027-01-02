#include <gtest/gtest.h>
#include <algorithm>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "app/Registry.hpp"
#include "app/Shipped.hpp"
#include "bundle/Builder.hpp"
#include "config/NotOffered.hpp"
#include "config/Service.hpp"
#include "http/ApiPaths.hpp"
#include "http/BasicCredentials.hpp"
#include "http/HeaderNames.hpp"
#include "identity/NodeIdentity.hpp"
#include "io/tests/Fixtures.hpp"
#include "logger/ILogOutput.hpp"
#include "logger/Logger.hpp"
#include "msg/Channel.hpp"
#include "msg/Message.hpp"
#include "net/Address.hpp"
#include "net/ISocket.hpp"
#include "net/tests/Fixtures.hpp"
#include "peer/Connections.hpp"
#include "protocol/BackupRequest.hpp"
#include "protocol/BuildRequest.hpp"
#include "protocol/ExportRequest.hpp"
#include "protocol/JobRemoved.hpp"
#include "protocol/JobsState.hpp"
#include "protocol/RestoreRequest.hpp"
#include "protocol/RunRequested.hpp"
#include "protocol/TasksState.hpp"
#include "storage/DataNotFound.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"
#include "storage/tests/Fixtures.hpp"
#include "types/Constants.hpp"
#include "types/Converter.hpp"
#include "types/Json.hpp"

using app::Registry;
using app::Shipped;
using bundle::Builder;
using config::NotOffered;
using config::Service;
using fixtures::answer_to;
using fixtures::connect_when_listening;
using fixtures::MemorySource;
using fixtures::ScratchDirectory;
using fixtures::write_file;
using http::authorization_header;
using http::BasicCredentials;
using http::config_listen_host;
using identity::NodeIdentity;
using logger::ILogOutput;
using logger::Logger;
using msg::Channel;
using net::Address;
using net::ISocket;
using peer::Connections;
using protocol::BackupRequest;
using protocol::BuildRequest;
using protocol::ExportRequest;
using protocol::JobRemoved;
using protocol::JobsState;
using protocol::RestoreRequest;
using protocol::RunRequested;
using protocol::TasksState;
using std::any_of;
using std::async;
using std::byte;
using std::invalid_argument;
using std::launch;
using std::make_shared;
using std::make_unique;
using std::mutex;
using std::nullopt;
using std::optional;
using std::scoped_lock;
using std::shared_ptr;
using std::size_t;
using std::string;
using std::string_view;
using std::system_error;
using std::to_string;
using std::unique_ptr;
using std::vector;
using std::chrono::milliseconds;
using std::chrono::seconds;
using std::chrono::steady_clock;
using std::filesystem::exists;
using storage::DataNotFound;
using storage::IDataSource;
using storage::Identifier;
using testing::Test;
using types::Converter;
using types::Json;
using types::Kilobyte;
using types::Megabyte;

// The tests take these, which the service posts from other files, so nothing
// here would make their messages' virtual to_string(), which next<>() casts
// to.
template class msg::Message<Connections::DialRequested>;
template class msg::Message<BackupRequest>;
template class msg::Message<BuildRequest>;
template class msg::Message<ExportRequest>;
template class msg::Message<RestoreRequest>;
template class msg::Message<DataNotFound>;
template class msg::Message<JobRemoved>;
template class msg::Message<RunRequested>;

namespace {

using AddressDialed = Connections::AddressDialed;
using DialRequested = Connections::DialRequested;
using Port = Address::Port;
using Settings = Service::Settings;

// How long to wait, at most, for the service to post a message.
constexpr auto wait_timeout = seconds(30);

// A main port for the tests that name /config's port, so that it is not used.
constexpr Port main_port = 8'080;

// Where the main port listens: every interface.
constexpr string_view main_host = "::";

// The endpoint the node names itself at when it does not know the address it
// is reached at (HttpApi §10.1).
constexpr string_view own_endpoint = "http://localhost:8080";

// The highest port there is.
constexpr Port highest_port = 65'535;

// Has the system pick /config's port.
constexpr optional<Port> any_port = 0;

constexpr string_view admin = "admin:secret";

// What has a browser ask for a username and password (RFC 7617 §2, §2.1).
constexpr string_view challenge = R"(Basic realm="Libranet /config", charset="UTF-8")";

// Where the main port listens, on port.
Address main_at(Port port) {
    return {main_host, port};
}

// Those the node list names the node at.
vector<string> own_endpoints() {
    return {string(own_endpoint)};
}

// The hosts /config is served as by default, as network.config_hosts names
// them.
vector<string> default_hosts() {
    return {"localhost", "127.0.0.1", "::1"};
}

// The Python node's, as they are by default, but for port and hosts: a
// request waits 75 seconds for what came of its dial.
Settings settings_with(optional<Port> port, vector<string> hosts = default_hosts()) {
    Settings settings;

    settings.port = port;
    settings.hosts = std::move(hosts);
    return settings;
}

// The file the /config application of the tests has at /config/.
constexpr string_view page = "<html>the /config page</html>";

// The /config application, put in store, with files at paths that are the
// API's, and at others that begin as those do.
Identifier put_application(const IDataSource::Ptr& store) {
    Builder builder(store, Megabyte);

    builder.add("index.html", Converter::bytes_of(page));
    builder.add("apix", Converter::bytes_of("beside the API"));

    for (const auto* const path : {"api/index.html", "api/node", "api/extra"}) {
        builder.add(path, Converter::bytes_of("beneath the API"));
    }

    return builder.store_bundle();
}

// The headers of a request from a page of /config, each ending in CRLF. The
// port Host names is not compared with the one the service listens on.
constexpr string_view from_config_page =
    "Host: 127.0.0.1:8180\r\nReferer: http://127.0.0.1:8180/config/\r\n";

// Of a bundle that nothing holds.
constexpr string_view an_export =
    R"({"bundle": "sha256/2cf24dba5fb0a30e26e83b2ac5b9e29e1b161e5c1fa7425e73043362938b9824",)"
    R"( "archive": "/nosuch/site.zip"})";

// The same, to be restored into a folder that is not there.
constexpr string_view a_restore =
    R"({"bundle": "sha256/2cf24dba5fb0a30e26e83b2ac5b9e29e1b161e5c1fa7425e73043362938b9824",)"
    R"( "directory": "/nosuch/site"})";

// The reference node's Content-Security-Policy (HttpApi §2.3.3).
constexpr string_view policy =
    "default-src 'self'; script-src 'self' 'unsafe-inline'; style-src 'self' 'unsafe-inline'; "
    "base-uri 'none'; form-action 'self'; frame-ancestors 'none'";

// The Authorization header giving user_pass, ending in CRLF.
string authorization(string_view user_pass) {
    return string(authorization_header) + ": "
           + BasicCredentials(user_pass).to_string() + "\r\n";
}

// A request for target, by method, with no body, carrying headers, each
// ending in CRLF, on a connection the service closes once it answers.
string request_with(string_view method, string_view target, string_view headers) {
    return string(method) + " " + string(target) + " HTTP/1.1\r\n" + string(headers)
           + "Connection: close\r\nContent-Length: 0\r\n\r\n";
}

// A request for target, by method, from a page of /config, giving the
// credential user_pass.
string request_of(string_view method, string_view target, string_view user_pass = admin) {
    return request_with(method, target, string(from_config_page) + authorization(user_pass));
}

string get(string_view target) {
    return request_of("GET", target);
}

// A POST of body, which is JSON, to target, carrying headers, each ending in
// CRLF.
string post_with(string_view target, string_view body, string_view headers) {
    return "POST " + string(target) + " HTTP/1.1\r\n" + string(headers)
           + "Content-Type: application/json\r\nConnection: close\r\nContent-Length: "
           + to_string(body.size()) + "\r\n\r\n" + string(body);
}

// A POST asking for address to be dialed, carrying headers, each ending in
// CRLF.
string post_address_with(string_view address, string_view headers) {
    return post_with("/config/api/connections", R"({"address": ")" + string(address) + R"("})",
                     headers);
}

// A POST asking for address to be dialed, from a page of /config, giving the
// credential admin.
string post_address(string_view address) {
    return post_address_with(address, string(from_config_page) + authorization(admin));
}

// Whether answer carries the header name, with value.
bool has_header(const string& answer, string_view name, string_view value) {
    return string::npos != answer.find("\r\n" + string(name) + ": " + string(value) + "\r\n");
}

// The body of answer, after its head.
string body_of(const string& answer) {
    const auto end_of_head = answer.find("\r\n\r\n");

    return string::npos == end_of_head ? "" : answer.substr(end_of_head + 4);
}

// Whether answer's status line is HTTP/1.1 and status.
bool has_status(const string& answer, string_view status) {
    return 0 == answer.rfind("HTTP/1.1 " + string(status) + "\r\n", 0);
}

// Whether answer is 404, about:blank, with detail.
bool is_not_found_saying(const string& answer, string_view detail) {
    if (!has_status(answer, "404 Not Found")
        || !has_header(answer, "Content-Type", "application/problem+json")) {
        return false;
    }

    const auto problem = Json::parse(body_of(answer));

    return "about:blank" == problem.at("type").string() && problem.at("detail").string() == detail;
}

// A socket listening at the loopback address, on a port the system picks.
ISocket::Ptr listening() {
    auto socket = ISocket::bind({config_listen_host, 0});

    socket->listen(1);
    return socket;
}

// A socket listening as listening()'s does, on a port with another
// Service::port_step above it.
ISocket::Ptr listening_below_another() {
    auto socket = listening();

    while (socket->local_address().port() > highest_port - Service::port_step) {
        socket = listening();
    }

    return socket;
}

// A port at the loopback address that nothing listens on now.
Port free_port() {
    return listening()->local_address().port();
}

// The port port_step below port.
Port below(Port port) {
    return static_cast<Port>(port - Service::port_step);
}

// The lines the log writes, from any thread.
struct KeptLines {
    mutex lock;
    vector<string> lines;
};

// Keeps each line it is given, behind a lock, as the service logs from a
// thread of its own.
class LockedOutput : public ILogOutput {
public:
    explicit LockedOutput(shared_ptr<KeptLines> kept)
        : m_kept(std::move(kept)) {}

    void log(string_view line) override {
        const scoped_lock guard(m_kept->lock);

        m_kept->lines.emplace_back(line);
    }

private:
    shared_ptr<KeptLines> m_kept;
};

// Each test has a data directory, holding the node's key, whose public key
// is in a store, and a service with a port the system picked. It keeps what
// is logged.
class ConfigServiceTest : public Test {
protected:
    void SetUp() override {
        Logger::remove_all_outputs();
        Logger::add_output(make_unique<LockedOutput>(m_kept));
        Logger::reset_levels(Logger::Level::Info);
        m_service = make_unique<Service>(m_identity, m_registry, m_store, data_dir(),
                                         main_at(main_port), own_endpoints(),
                                         settings_with(any_port));
    }

    void TearDown() override {
        m_service.reset();
        Logger::remove_all_outputs();
    }

    [[nodiscard]] const Address& address() const noexcept {
        return m_service->local_address();
    }

    [[nodiscard]] const std::filesystem::path& data_dir() const noexcept {
        return m_directory.path();
    }

    [[nodiscard]] const NodeIdentity& identity() const noexcept {
        return m_identity;
    }

    [[nodiscard]] Registry& registry() noexcept {
        return m_registry;
    }

    [[nodiscard]] IDataSource::Ptr store() const {
        return m_store;
    }

    [[nodiscard]] bool captured() const {
        return exists(data_dir() / "config-credential");
    }

    // Whether the service signed answer as the node.
    [[nodiscard]] bool is_signed_by_node(const string& answer) const {
        return string::npos != answer.find(";keyid=\"" + m_identity.id().to_string() + "\"");
    }

    // Whether a line the log wrote holds text.
    [[nodiscard]] bool logged(string_view text) const {
        const scoped_lock guard(m_kept->lock);

        return any_of(m_kept->lines.begin(), m_kept->lines.end(),
                      [text](const string& line) {
            return string::npos != line.find(text);
        });
    }

    // Each line the log wrote, one after another.
    [[nodiscard]] string log_text() const {
        const scoped_lock guard(m_kept->lock);
        string text;

        for (const auto& line : m_kept->lines) {
            text += line + "\n";
        }

        return text;
    }

    void stop() noexcept {
        m_service.reset();
    }

private:
    ScratchDirectory m_directory;
    shared_ptr<MemorySource> m_store = make_shared<MemorySource>();
    NodeIdentity m_identity{m_directory.path() / "node-key.pem", *m_store};
    Registry m_registry{m_directory.path(), {{"config", put_application(m_store)}}};
    shared_ptr<KeptLines> m_kept = make_shared<KeptLines>();
    unique_ptr<Service> m_service;
};

} // namespace

TEST_F(ConfigServiceTest, ListensAtTheLoopbackAddressAlone) {
    EXPECT_EQ(address().host(), "127.0.0.1");
    EXPECT_NE(address().port(), 0);
}

TEST_F(ConfigServiceTest, LogsWhereConfigIs) {
    const auto where = "/config is at http://127.0.0.1:" + to_string(address().port())
                       + "/config/";

    EXPECT_TRUE(logged(where)) << log_text();
}

TEST_F(ConfigServiceTest, ListensOnThePortNamed) {
    const auto port = free_port();
    const Service named(identity(), registry(), store(), data_dir(), main_at(main_port),
                        own_endpoints(), settings_with(port));

    EXPECT_EQ(named.local_address().port(), port);
}

// With no port named, it takes the main port's plus 100 when nothing has
// it.
TEST_F(ConfigServiceTest, TakesTheFirstPortAboveTheMainPortWhenNoneIsNamed) {
    const auto port = free_port();
    const Service above(identity(), registry(), store(), data_dir(), main_at(below(port)),
                        own_endpoints(), settings_with(nullopt));

    EXPECT_EQ(above.local_address().port(), port);
}

// The port 100 above the main port is taken, so it takes one of 200 above,
// 300 above, and so on.
TEST_F(ConfigServiceTest, PassesOverAPortTaken) {
    const auto taken = listening_below_another();
    const auto taken_port = taken->local_address().port();
    const auto main = below(taken_port);
    const Service above(identity(), registry(), store(), data_dir(), main_at(main),
                        own_endpoints(), settings_with(nullopt));
    const auto port = above.local_address().port();

    EXPECT_GT(port, taken_port);
    EXPECT_EQ((port - main) % Service::port_step, 0);
    EXPECT_TRUE(logged("Cannot listen for /config on port " + to_string(taken_port)))
        << log_text();
    EXPECT_TRUE(logged("/config is at http://127.0.0.1:" + to_string(port) + "/config/"))
        << log_text();
}

// A port named is that port or none.
TEST_F(ConfigServiceTest, RefusesAPortNamedThatIsTaken) {
    const auto taken = listening();

    EXPECT_THROW(const Service refused(identity(), registry(), store(), data_dir(),
                                       main_at(main_port), own_endpoints(),
                                       settings_with(taken->local_address().port())),
                 system_error);
}

TEST_F(ConfigServiceTest, RefusesAMainPortLeavingNoPortAboveIt) {
    constexpr Port above_the_highest_main = highest_port - Service::port_step + 1;

    EXPECT_THROW(const Service refused(identity(), registry(), store(), data_dir(),
                                       main_at(above_the_highest_main), own_endpoints(),
                                       settings_with(nullopt)),
                 invalid_argument);
}

TEST_F(ConfigServiceTest, RefusesANodeNamedAtNoEndpoint) {
    EXPECT_THROW(const Service refused(identity(), registry(), store(), data_dir(),
                                       main_at(main_port), {}, settings_with(any_port)),
                 invalid_argument);
}

TEST_F(ConfigServiceTest, ListsItsEndpoints) {
    const vector<string> expected{
        "GET /config/api",
        "GET /config/api/node",
        "POST /config/api/connections",
        "GET /config/api/applications",
        "POST /config/api/applications",
        "PATCH /config/api/applications/{name}",
        "DELETE /config/api/applications/{name}",
        "GET /config/api/builds",
        "POST /config/api/builds",
        "GET /config/api/exports",
        "POST /config/api/exports",
        "GET /config/api/restores",
        "POST /config/api/restores",
        "GET /config/api/backups",
        "POST /config/api/backups",
        "DELETE /config/api/backups/{job_id}",
        "POST /config/api/backups/{job_id}/run",
    };
    const auto answer = answer_to(address(), get("/config/api"));

    ASSERT_TRUE(has_status(answer, "200 OK")) << answer;
    EXPECT_TRUE(has_header(answer, "Content-Type", "application/json")) << answer;
    EXPECT_TRUE(is_signed_by_node(answer)) << answer;

    const auto endpoints = Json::parse(body_of(answer)).at("endpoints");
    vector<string> listed;

    for (const auto& endpoint : endpoints.array()) {
        listed.push_back(endpoint.at("method").string() + " " + endpoint.at("path").string());
        EXPECT_FALSE(endpoint.at("description").string().empty()) << listed.back();
    }

    EXPECT_EQ(listed, expected);
}

TEST_F(ConfigServiceTest, ListsItsEndpointsWhateverTheQuery) {
    const auto answer = answer_to(address(), get("/config/api?x=1"));

    EXPECT_TRUE(has_status(answer, "200 OK")) << answer;
}

TEST_F(ConfigServiceTest, RefusesAnyOtherMethodOfItsEndpoints) {
    for (const auto* const method : {"POST", "PUT", "DELETE", "HEAD"}) {
        const auto answer = answer_to(address(), request_of(method, "/config/api"));

        EXPECT_TRUE(has_status(answer, "405 Method Not Allowed")) << method << answer;
        EXPECT_TRUE(has_header(answer, "Allow", "GET")) << method << answer;
        EXPECT_TRUE(is_signed_by_node(answer)) << method << answer;
    }
}

TEST_F(ConfigServiceTest, SaysWhatTheNodeIs) {
    const auto answer = answer_to(address(), get("/config/api/node"));

    ASSERT_TRUE(has_status(answer, "200 OK")) << answer;
    EXPECT_TRUE(has_header(answer, "Content-Type", "application/json")) << answer;
    EXPECT_TRUE(is_signed_by_node(answer)) << answer;

    const auto node = Json::parse(body_of(answer));

    EXPECT_EQ(node.at("node_id").string(), identity().id().to_string());
    EXPECT_EQ(node.at("listen_address").string(), main_host);
    EXPECT_EQ(node.at("listen_port").integer(), main_port);
    EXPECT_EQ(node.at("advertised_endpoint").string(), own_endpoint);
}

TEST_F(ConfigServiceTest, RefusesAnyOtherMethodOfTheNode) {
    const auto answer = answer_to(address(), request_of("POST", "/config/api/node"));

    EXPECT_TRUE(has_status(answer, "405 Method Not Allowed")) << answer;
    EXPECT_TRUE(has_header(answer, "Allow", "GET")) << answer;
    EXPECT_TRUE(is_signed_by_node(answer)) << answer;
}

TEST_F(ConfigServiceTest, ChallengesARequestForTheNodeWithoutTheCredential) {
    const auto answer =
        answer_to(address(), request_with("GET", "/config/api/node", from_config_page));

    EXPECT_TRUE(has_status(answer, "401 Unauthorized")) << answer;
    EXPECT_TRUE(has_header(answer, "WWW-Authenticate", challenge)) << answer;
}

// A path beneath /config that is outside /config/api, as /config/apix is, is
// the application's.
TEST_F(ConfigServiceTest, ServesTheConfigApplication) {
    struct Served {
        string_view target;
        string_view body;
    };

    for (const auto& served : {
             Served{"/config/", page},
             Served{"/config/?x=1", page},
             Served{"/config/index.html", page},
             Served{"/config/apix", "beside the API"},
         }) {
        const auto answer = answer_to(address(), get(served.target));

        EXPECT_TRUE(has_status(answer, "200 OK")) << served.target << answer;
        EXPECT_TRUE(is_signed_by_node(answer)) << served.target << answer;
        EXPECT_EQ(body_of(answer), served.body) << served.target;
    }
}

TEST_F(ConfigServiceTest, SendsTheConfigApplicationsNameToItsPage) {
    const auto answer = answer_to(address(), get("/config"));

    EXPECT_TRUE(has_status(answer, "302 Found")) << answer;
    EXPECT_TRUE(has_header(answer, "Location", "/config/")) << answer;
    EXPECT_TRUE(is_signed_by_node(answer)) << answer;
}

TEST_F(ConfigServiceTest, ServesNothingTheConfigApplicationDoesNotHold) {
    for (const auto* const target : {"/config/x", "/config/docs/", "/config/../config/"}) {
        const auto answer = answer_to(address(), get(target));

        EXPECT_TRUE(is_not_found_saying(answer, "No application has a file at this path."))
            << target << answer;
        EXPECT_TRUE(is_signed_by_node(answer)) << target << answer;
    }
}

// As the application's bundle records it.
TEST_F(ConfigServiceTest, HeadOfThePageHasItsTagAndNoBody) {
    const auto answer = answer_to(address(), request_of("HEAD", "/config/"));
    const auto tag = "\"sha256-" + Identifier::of(Converter::bytes_of(page)).hash() + "\"";

    EXPECT_TRUE(has_status(answer, "200 OK")) << answer;
    EXPECT_TRUE(has_header(answer, "ETag", tag)) << answer;
    EXPECT_TRUE(has_header(answer, "Content-Type", "text/html")) << answer;
    EXPECT_TRUE(has_header(answer, "Content-Length", to_string(page.size()))) << answer;
    EXPECT_TRUE(is_signed_by_node(answer)) << answer;
    EXPECT_EQ(body_of(answer), "");
}

TEST_F(ConfigServiceTest, RefusesAnyOtherMethodOfThePage) {
    for (const auto* const method : {"POST", "PUT", "DELETE"}) {
        const auto answer = answer_to(address(), request_of(method, "/config/"));

        EXPECT_TRUE(has_status(answer, "405 Method Not Allowed")) << method << answer;
        EXPECT_TRUE(has_header(answer, "Allow", "GET, HEAD")) << method << answer;
        EXPECT_TRUE(is_signed_by_node(answer)) << method << answer;
    }
}

// However the path is spelled (HttpApi §2.3).
TEST_F(ConfigServiceTest, NeverServesWhatTheApplicationHoldsBeneathItsApi) {
    for (const auto* const target : {
             "/config/api/",
             "/config/api/extra",
             "/config/%61pi/extra",
             "/config/api%2Fextra",
             "/config//api/extra",
             "/config/./api/extra",
         }) {
        const auto answer = answer_to(address(), get(target));

        EXPECT_TRUE(has_status(answer, "404 Not Found")) << target << answer;
        EXPECT_EQ(answer.find("beneath the API"), string::npos) << target << answer;
    }
}

// Whether there is no such application, its bundle is not here, or it is one
// the node cannot read.
TEST_F(ConfigServiceTest, ServesItsApiWhetherOrNotTheApplicationCanBeRead) {
    struct Unread {
        Shipped::BundlesByName bundles;
        string_view status;
    };

    const auto missing = Identifier::of(Converter::bytes_of("a bundle not stored"));
    const auto unusable = Identifier::of(Converter::bytes_of("not a bundle"));
    auto settings = settings_with(any_port);

    store()->put(unusable, Converter::bytes_of("not a bundle"));
    settings.part_settings.part_wait_ms = milliseconds(0);

    for (const auto& unread : {
             Unread{{}, "404 Not Found"},
             Unread{{{"config", missing}}, "503 Service Unavailable"},
             Unread{{{"config", unusable}}, "500 Internal Server Error"},
         }) {
        Registry applications(data_dir(), unread.bundles);
        const Service service(identity(), applications, store(), data_dir(), main_at(main_port),
                              own_endpoints(), settings);
        const auto page_answer = answer_to(service.local_address(), get("/config/"));
        const auto api_answer = answer_to(service.local_address(), get("/config/api"));

        EXPECT_TRUE(has_status(page_answer, unread.status)) << page_answer;
        EXPECT_TRUE(has_status(api_answer, "200 OK")) << unread.status << api_answer;
    }
}

// The other endpoints beneath /config/api come later.
TEST_F(ConfigServiceTest, ServesNothingElseBeneathItsEndpoints) {
    for (const auto* const target : {"/config/api/", "/config/api/node/", "/config/api/nodes"}) {
        const auto answer = answer_to(address(), get(target));

        EXPECT_TRUE(has_status(answer, "404 Not Found")) << target << answer;
        EXPECT_TRUE(is_signed_by_node(answer)) << target << answer;
    }
}

// Answered as peer::Connections answers once its dial is over.
TEST_F(ConfigServiceTest, ConnectsToANode) {
    const auto node = Identifier::of({byte{'n'}, byte{'o'}, byte{'d'}});
    Channel dials(DialRequested::name);
    auto answer = async(launch::async, [this] {
        return answer_to(address(), post_address("http://127.0.0.1:8080"));
    });
    const auto dial = dials.next<DialRequested>(wait_timeout).value_or(DialRequested{});

    ASSERT_FALSE(dial.dial_id.empty());
    EXPECT_EQ(dial.endpoint, "http://127.0.0.1:8080");
    Channel::post(AddressDialed::name,
                  AddressDialed{dial.dial_id, AddressDialed::Outcome::Connected, node, ""});

    const auto answered = answer.get();

    ASSERT_TRUE(has_status(answered, "200 OK")) << answered;
    EXPECT_TRUE(has_header(answered, "Content-Type", "application/json")) << answered;
    EXPECT_TRUE(is_signed_by_node(answered)) << answered;
    EXPECT_EQ(Json::parse(body_of(answered)).at("node_id").string(), node.to_string());
}

// Nothing dials, so the default would have it wait five seconds more than the
// dial's own time.
TEST_F(ConfigServiceTest, WaitsForADialOnlyAsLongAsItIsGiven) {
    constexpr milliseconds dial_time(1);
    constexpr auto most = seconds(5);
    auto settings = settings_with(any_port);

    settings.dial_limits.connect_timeout_ms = dial_time;
    settings.dial_limits.request_timeout_ms = dial_time;
    settings.dial_report_time_ms = milliseconds(0);

    const Service service(identity(), registry(), store(), data_dir(), main_at(main_port),
                          own_endpoints(), settings);
    const auto asked = steady_clock::now();
    const auto answer = answer_to(service.local_address(), post_address("http://127.0.0.1:8080"));

    EXPECT_TRUE(has_status(answer, "504 Gateway Timeout")) << answer;
    EXPECT_LT(steady_clock::now() - asked, most);
}

TEST_F(ConfigServiceTest, ConnectingIsBehindTheGuard) {
    Channel dials(DialRequested::name);
    const auto answer =
        answer_to(address(), post_address_with("http://127.0.0.1:8080", from_config_page));

    EXPECT_TRUE(has_status(answer, "401 Unauthorized")) << answer;
    EXPECT_TRUE(dials.empty());
}

TEST_F(ConfigServiceTest, RegistersAndRemovesAnApplication) {
    constexpr string_view name = "wiki";
    const auto bundle = Identifier::of(Converter::bytes_of(name)).to_string();
    const auto body = R"({"name": "wiki", "bundle": ")" + bundle + R"("})";
    const auto added = answer_to(address(), post_with("/config/api/applications", body,
                                                      string(from_config_page)
                                                          + authorization(admin)));

    EXPECT_TRUE(has_status(added, "200 OK")) << added;
    EXPECT_TRUE(is_signed_by_node(added)) << added;
    EXPECT_EQ(registry().applications().count(string(name)), 1U);

    const auto listed = answer_to(address(), get("/config/api/applications"));

    ASSERT_TRUE(has_status(listed, "200 OK")) << listed;
    EXPECT_EQ(Json::parse(body_of(listed)).at("applications").at(string(name)).string(), bundle);

    const auto removed =
        answer_to(address(), request_of("DELETE", "/config/api/applications/wiki"));

    EXPECT_TRUE(has_status(removed, "204 No Content")) << removed;
    EXPECT_TRUE(is_signed_by_node(removed)) << removed;
    EXPECT_EQ(registry().applications().count(string(name)), 0U);
}

TEST_F(ConfigServiceTest, RegisteringAnApplicationIsBehindTheGuard) {
    const auto answer = answer_to(address(), post_with("/config/api/applications", "{}",
                                                       from_config_page));

    EXPECT_TRUE(has_status(answer, "401 Unauthorized")) << answer;
}

// Nothing here does the build, and so nothing reports it until the test does.
TEST_F(ConfigServiceTest, TakesABuildAndListsThoseReported) {
    Channel requests(BuildRequest::name);
    const auto unreported = answer_to(address(), get("/config/api/builds"));

    EXPECT_TRUE(has_status(unreported, "503 Service Unavailable")) << unreported;
    EXPECT_TRUE(has_header(unreported, "Retry-After", "5")) << unreported;
    EXPECT_TRUE(is_signed_by_node(unreported)) << unreported;

    const auto accepted = answer_to(address(), post_with("/config/api/builds",
                                                         R"({"directory": "/nosuch/site"})",
                                                         string(from_config_page)
                                                             + authorization(admin)));

    EXPECT_TRUE(has_status(accepted, "202 Accepted")) << accepted;
    EXPECT_TRUE(is_signed_by_node(accepted)) << accepted;
    EXPECT_TRUE(requests.next<BuildRequest>(wait_timeout).has_value());

    Channel::post(TasksState{});

    const auto deadline = steady_clock::now() + wait_timeout;
    auto listed = answer_to(address(), get("/config/api/builds"));

    while (!has_status(listed, "200 OK") && steady_clock::now() < deadline) {
        listed = answer_to(address(), get("/config/api/builds"));
    }

    EXPECT_EQ(body_of(listed), R"({"builds":[]})") << listed;
}

// Nothing here does the export either.
TEST_F(ConfigServiceTest, TakesAnExportAndListsThoseReported) {
    Channel requests(ExportRequest::name);
    const auto unreported = answer_to(address(), get("/config/api/exports"));

    EXPECT_TRUE(has_status(unreported, "503 Service Unavailable")) << unreported;
    EXPECT_TRUE(is_signed_by_node(unreported)) << unreported;

    const auto accepted = answer_to(address(), post_with("/config/api/exports", an_export,
                                                         string(from_config_page)
                                                             + authorization(admin)));

    EXPECT_TRUE(has_status(accepted, "202 Accepted")) << accepted;
    EXPECT_TRUE(is_signed_by_node(accepted)) << accepted;
    EXPECT_TRUE(requests.next<ExportRequest>(wait_timeout).has_value());

    Channel::post(TasksState{});

    const auto deadline = steady_clock::now() + wait_timeout;
    auto listed = answer_to(address(), get("/config/api/exports"));

    while (!has_status(listed, "200 OK") && steady_clock::now() < deadline) {
        listed = answer_to(address(), get("/config/api/exports"));
    }

    EXPECT_EQ(body_of(listed), R"({"exports":[]})") << listed;
}

// Nor the restore.
TEST_F(ConfigServiceTest, TakesARestoreAndListsThoseReported) {
    Channel requests(RestoreRequest::name);
    const auto unreported = answer_to(address(), get("/config/api/restores"));

    EXPECT_TRUE(has_status(unreported, "503 Service Unavailable")) << unreported;
    EXPECT_TRUE(is_signed_by_node(unreported)) << unreported;

    const auto accepted = answer_to(address(), post_with("/config/api/restores", a_restore,
                                                         string(from_config_page)
                                                             + authorization(admin)));

    EXPECT_TRUE(has_status(accepted, "202 Accepted")) << accepted;
    EXPECT_TRUE(is_signed_by_node(accepted)) << accepted;
    EXPECT_TRUE(requests.next<RestoreRequest>(wait_timeout).has_value());

    Channel::post(TasksState{});

    const auto deadline = steady_clock::now() + wait_timeout;
    auto listed = answer_to(address(), get("/config/api/restores"));

    while (!has_status(listed, "200 OK") && steady_clock::now() < deadline) {
        listed = answer_to(address(), get("/config/api/restores"));
    }

    EXPECT_EQ(body_of(listed), R"({"restores":[]})") << listed;
}

// Nothing here keeps the jobs, and so nothing reports them until the test
// does.
TEST_F(ConfigServiceTest, TakesABackupJobAndListsThoseReported) {
    Channel requests(BackupRequest::name);
    const auto unreported = answer_to(address(), get("/config/api/backups"));

    EXPECT_TRUE(has_status(unreported, "503 Service Unavailable")) << unreported;
    EXPECT_TRUE(is_signed_by_node(unreported)) << unreported;

    const auto accepted = answer_to(address(), post_with("/config/api/backups",
                                                         R"({"directory": "/nosuch/site"})",
                                                         string(from_config_page)
                                                             + authorization(admin)));

    EXPECT_TRUE(has_status(accepted, "202 Accepted")) << accepted;
    EXPECT_TRUE(is_signed_by_node(accepted)) << accepted;
    EXPECT_TRUE(requests.next<BackupRequest>(wait_timeout).has_value());

    Channel::post(JobsState{});

    const auto deadline = steady_clock::now() + wait_timeout;
    auto listed = answer_to(address(), get("/config/api/backups"));

    while (!has_status(listed, "200 OK") && steady_clock::now() < deadline) {
        listed = answer_to(address(), get("/config/api/backups"));
    }

    EXPECT_EQ(body_of(listed), R"({"jobs":[]})") << listed;
}

TEST_F(ConfigServiceTest, TakesWhatIsAskedOfABackupJob) {
    const string path = "/config/api/backups/7a85694611102783";
    Channel runs(RunRequested::name);
    Channel removals(JobRemoved::name);
    const auto run = answer_to(address(), request_of("POST", path + "/run"));
    const auto removed = answer_to(address(), request_of("DELETE", path));

    EXPECT_TRUE(has_status(run, "202 Accepted")) << run;
    EXPECT_TRUE(is_signed_by_node(run)) << run;
    EXPECT_TRUE(runs.next<RunRequested>(wait_timeout).has_value());
    EXPECT_TRUE(has_status(removed, "202 Accepted")) << removed;
    EXPECT_TRUE(is_signed_by_node(removed)) << removed;
    EXPECT_TRUE(removals.next<JobRemoved>(wait_timeout).has_value());
}

TEST_F(ConfigServiceTest, AskingForABackupIsBehindTheGuard) {
    const Channel runs(RunRequested::name);
    const auto answer = answer_to(address(),
                                  request_with("POST", "/config/api/backups/7a85694611102783/run",
                                               from_config_page));

    EXPECT_TRUE(has_status(answer, "401 Unauthorized")) << answer;
    EXPECT_TRUE(runs.empty());
}

TEST_F(ConfigServiceTest, AskingForABuildIsBehindTheGuard) {
    const Channel requests(BuildRequest::name);
    const auto answer = answer_to(address(), post_with("/config/api/builds",
                                                       R"({"directory": "/nosuch/site"})",
                                                       from_config_page));

    EXPECT_TRUE(has_status(answer, "401 Unauthorized")) << answer;
    EXPECT_TRUE(requests.empty());
}

TEST_F(ConfigServiceTest, AskingForAnExportIsBehindTheGuard) {
    const Channel requests(ExportRequest::name);
    const auto answer = answer_to(address(), post_with("/config/api/exports", an_export,
                                                       from_config_page));

    EXPECT_TRUE(has_status(answer, "401 Unauthorized")) << answer;
    EXPECT_TRUE(requests.empty());
}

TEST_F(ConfigServiceTest, AskingForARestoreIsBehindTheGuard) {
    const Channel requests(RestoreRequest::name);
    const auto answer = answer_to(address(), post_with("/config/api/restores", a_restore,
                                                       from_config_page));

    EXPECT_TRUE(has_status(answer, "401 Unauthorized")) << answer;
    EXPECT_TRUE(requests.empty());
}

// A request waits 75 seconds for what came of its dial with the Python
// node's limits, but is let go at once.
TEST_F(ConfigServiceTest, StopsWithinFiveSecondsWithARequestWaitingOnADial) {
    constexpr auto most = seconds(5);
    Channel dials(DialRequested::name);
    const auto answer = async(launch::async, [this] {
        return answer_to(address(), post_address("http://127.0.0.1:8080"));
    });

    ASSERT_TRUE(dials.next<DialRequested>(wait_timeout).has_value());

    const auto stopping = steady_clock::now();

    stop();

    EXPECT_LT(steady_clock::now() - stopping, most);
    answer.wait();
}

// A request waits 10 seconds by default for a bundle the store lacks, but is
// let go at once.
TEST_F(ConfigServiceTest, StopsWithinFiveSecondsWithARequestWaitingForTheApplication) {
    constexpr auto most = seconds(5);
    const auto missing = Identifier::of(Converter::bytes_of("a bundle not stored"));
    Registry applications(data_dir(), {{"config", missing}});
    Channel sought(DataNotFound::name);
    auto service = make_unique<Service>(identity(), applications, store(), data_dir(),
                                        main_at(main_port), own_endpoints(),
                                        settings_with(any_port));
    const auto answer =
        async(launch::async, [service_address = service->local_address()] {
        return answer_to(service_address, get("/config/"));
    });

    ASSERT_TRUE(sought.next<DataNotFound>(wait_timeout).has_value());

    const auto stopping = steady_clock::now();

    service.reset();

    EXPECT_LT(steady_clock::now() - stopping, most);
    answer.wait();
}

// Each section of the shared page that a later phase brings shows what the
// node answers.
TEST_F(ConfigServiceTest, SaysWhatTheNodeDoesNotOfferYet) {
    struct Asked {
        string_view method;
        string_view target;
        string_view detail;
    };

    for (const auto& asked : {
             Asked{"GET", "/config/api/metadata", "This node does not offer metadata yet."},
             Asked{
                 "DELETE",
                 "/config/api/trust/sha256/abc",
                 "This node does not offer trust lists yet.",
             },
             Asked{
                 "PUT",
                 "/config/api/connecting",
                 "This node does not offer connecting only to the nodes it trusts yet.",
             },
             Asked{"POST", "/config/api/karma/payments", "This node does not offer Karma yet."},
             Asked{"POST", "/config/api/users", "This node does not offer users yet."},
         }) {
        const auto answer = answer_to(address(), request_of(asked.method, asked.target));

        EXPECT_TRUE(is_not_found_saying(answer, asked.detail)) << asked.target << answer;
        EXPECT_TRUE(is_signed_by_node(answer)) << asked.target << answer;
    }
}

// Only the paths beneath those the page uses beneath them are what the node
// does not offer yet.
TEST_F(ConfigServiceTest, ServesNothingBeneathAPathNotOfferedThatThePageUsesAlone) {
    for (const auto* const target : {"/config/api/metadata/x", "/config/api/usersx"}) {
        const auto answer = answer_to(address(), get(target));

        EXPECT_TRUE(is_not_found_saying(answer, "No resource exists at this path."))
            << target << answer;
    }
}

TEST_F(ConfigServiceTest, DoesNotListWhatTheNodeDoesNotOfferYet) {
    const auto answer = answer_to(address(), get("/config/api"));
    const auto endpoints = Json::parse(body_of(answer)).at("endpoints");

    ASSERT_TRUE(has_status(answer, "200 OK")) << answer;

    for (const auto& endpoint : endpoints.array()) {
        const auto& path = endpoint.at("path").string();

        for (const auto& feature : NotOffered::features) {
            EXPECT_NE(path, feature.path) << answer;
        }
    }
}

TEST_F(ConfigServiceTest, ServesNothingOutsideConfig) {
    for (const auto* const target : {"/", "/data/nodes", "/data/seek", "/configuration"}) {
        const auto answer = answer_to(address(), get(target));

        EXPECT_TRUE(has_status(answer, "404 Not Found")) << target << answer;
        EXPECT_TRUE(is_signed_by_node(answer)) << target << answer;
    }
}

TEST_F(ConfigServiceTest, CapturesTheFirstCredentialGiven) {
    EXPECT_FALSE(captured());

    const auto answer = answer_to(address(), get("/config/api"));

    EXPECT_TRUE(has_status(answer, "200 OK")) << answer;
    EXPECT_TRUE(captured());
}

// Every path is behind the guard, those outside /config among them, and its
// challenge is signed as every answer is.
TEST_F(ConfigServiceTest, ChallengesARequestWithoutTheCredential) {
    for (const auto* const target :
         {"/config/api", "/config/", "/config/api/backups", "/data/nodes"}) {
        const auto answer = answer_to(address(), request_with("GET", target, from_config_page));

        EXPECT_TRUE(has_status(answer, "401 Unauthorized")) << target << answer;
        EXPECT_TRUE(has_header(answer, "WWW-Authenticate", challenge)) << target << answer;
        EXPECT_TRUE(is_signed_by_node(answer)) << target << answer;
    }

    EXPECT_FALSE(captured());
}

TEST_F(ConfigServiceTest, ChallengesACredentialThatDoesNotMatch) {
    (void)answer_to(address(), get("/config/api"));

    const auto answer = answer_to(address(), request_of("GET", "/config/api", "admin:other"));

    EXPECT_TRUE(has_status(answer, "401 Unauthorized")) << answer;
    EXPECT_TRUE(has_header(answer, "WWW-Authenticate", challenge)) << answer;
}

// With the credential removed, the next one given is taken (HttpApi §2.3.2).
TEST_F(ConfigServiceTest, CapturesANewCredentialOnceTheFileIsRemoved) {
    (void)answer_to(address(), get("/config/api"));
    std::filesystem::remove(data_dir() / "config-credential");

    const auto answer = answer_to(address(), request_of("GET", "/config/api", "admin:other"));

    EXPECT_TRUE(has_status(answer, "200 OK")) << answer;
}

TEST_F(ConfigServiceTest, StopsWithinFiveSecondsWithAClientConnected) {
    constexpr auto most = seconds(5);
    const auto client = connect_when_listening(address());

    client->send_all("GET /config/");

    const auto stopping = steady_clock::now();

    stop();

    EXPECT_LT(steady_clock::now() - stopping, most);
}

// Before the credential is looked at, so that none is captured, and signed
// as every answer is (HttpApi §2.3.3).
TEST_F(ConfigServiceTest, RefusesAnotherSitesPage) {
    const vector<string> refused{
        "Host: attacker.example:8180\r\nReferer: http://attacker.example:8180/config/\r\n",
        string(from_config_page) + "Sec-Fetch-Site: cross-site\r\n",
        string(from_config_page) + "Origin: http://127.0.0.1:8080\r\n",
        "Host: 127.0.0.1:8180\r\n",
        "Host: 127.0.0.1:8180\r\nReferer: http://127.0.0.1:8080/\r\n",
    };

    for (const auto& headers : refused) {
        const auto request = request_with("GET", "/config/api", headers + authorization(admin));
        const auto answer = answer_to(address(), request);

        EXPECT_TRUE(has_status(answer, "403 Forbidden")) << headers << answer;
        EXPECT_TRUE(is_signed_by_node(answer)) << headers << answer;
    }

    EXPECT_FALSE(captured());
}

// The root application's link to /config/ from the main port.
TEST_F(ConfigServiceTest, ServesAPageAPageOfTheSameSiteOpensInAWindow) {
    const string opened = "Host: 127.0.0.1:8180\r\nSec-Fetch-Site: same-site\r\n"
                          "Sec-Fetch-Mode: navigate\r\nSec-Fetch-Dest: document\r\n";
    const auto answer =
        answer_to(address(), request_with("GET", "/config/", opened + authorization(admin)));

    EXPECT_TRUE(has_status(answer, "200 OK")) << answer;
    EXPECT_TRUE(captured());
}

TEST_F(ConfigServiceTest, IsServedAsTheHostsItIsGiven) {
    const Service named(identity(), registry(), store(), data_dir(), main_at(main_port),
                        own_endpoints(), settings_with(any_port, {"node.example"}));
    const auto served = answer_to(named.local_address(),
                                  request_with("GET", "/config/api",
                                               "Host: node.example:8180\r\n"
                                               "Referer: http://node.example:8180/config/\r\n"
                                                   + authorization(admin)));
    const auto refused = answer_to(named.local_address(),
                                   request_with("GET", "/config/api",
                                                "Host: other.example:8180\r\n"
                                                "Referer: http://other.example:8180/config/\r\n"
                                                    + authorization(admin)));

    EXPECT_TRUE(has_status(served, "200 OK")) << served;
    EXPECT_TRUE(has_status(refused, "403 Forbidden")) << refused;
}

// HttpApi §2.3.3.
TEST_F(ConfigServiceTest, EveryAnswerCarriesThePolicyAndGrantsNoOtherOrigin) {
    const vector<string> requests{
        get("/config/api"),
        get("/config/"),
        get("/config"),
        get("/config/x"),
        request_of("GET", "/config/api", "admin:other"),
        request_of("POST", "/config/api"),
        get("/data/nodes"),
        request_with("GET", "/config/api", "Host: attacker.example\r\n"),
    };

    for (const auto& request : requests) {
        const auto answer = answer_to(address(), request);

        EXPECT_TRUE(has_header(answer, "Content-Security-Policy", policy)) << request << answer;
        EXPECT_EQ(answer.find("Access-Control-"), string::npos) << request << answer;
    }
}

// The answers the server sends by itself, which the guard never sees, carry
// the policy too: to a request it cannot read, to a body it does not take,
// and when the guard throws, here for a credential file far larger than a
// hash.
TEST_F(ConfigServiceTest, TheServersOwnAnswersCarryThePolicy) {
    constexpr size_t large = 64 * Kilobyte;

    write_file(data_dir() / "config-credential", string(large, '$'));

    const vector<string> requests{
        "\r\n",
        "GET /config/ HTTP/1.1\r\nNo colon here\r\n",
        "POST /config/api HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n",
        get("/config/"),
    };

    for (const auto& request : requests) {
        const auto answer = answer_to(address(), request);

        EXPECT_FALSE(has_status(answer, "200 OK")) << request << answer;
        EXPECT_TRUE(has_header(answer, "Content-Security-Policy", policy)) << request << answer;
    }
}
