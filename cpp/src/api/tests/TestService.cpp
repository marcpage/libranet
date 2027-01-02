#include <gtest/gtest.h>
#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include "api/Service.hpp"
#include "app/Registry.hpp"
#include "http/Url.hpp"
#include "identity/NodeIdentity.hpp"
#include "logger/ILogOutput.hpp"
#include "logger/Logger.hpp"
#include "msg/Channel.hpp"
#include "msg/Message.hpp"
#include "net/Address.hpp"
#include "net/ISocket.hpp"
#include "net/tests/Fixtures.hpp"
#include "protocol/NodeList.hpp"
#include "protocol/SeekList.hpp"
#include "stats/Recorder.hpp"
#include "storage/DataNotFound.hpp"
#include "storage/DataStored.hpp"
#include "storage/HashPrefix.hpp"
#include "storage/Identifier.hpp"
#include "storage/SearchAnswered.hpp"
#include "storage/tests/Fixtures.hpp"
#include "types/Converter.hpp"

using api::Service;
using app::Registry;
using fixtures::answer_to;
using fixtures::connect_when_listening;
using fixtures::hello;
using fixtures::hello_hash;
using fixtures::MemorySource;
using fixtures::ScratchDirectory;
using http::Url;
using identity::NodeIdentity;
using logger::ILogOutput;
using logger::Logger;
using msg::Channel;
using net::Address;
using protocol::NodeList;
using protocol::SeekList;
using stats::Recorder;
using std::any_of;
using std::invalid_argument;
using std::make_shared;
using std::make_unique;
using std::mutex;
using std::pair;
using std::scoped_lock;
using std::shared_ptr;
using std::size_t;
using std::string;
using std::string_view;
using std::system_error;
using std::to_string;
using std::uint16_t;
using std::unique_ptr;
using std::vector;
using std::chrono::milliseconds;
using std::chrono::seconds;
using std::chrono::steady_clock;
using std::this_thread::sleep_for;
using storage::DataNotFound;
using storage::DataStored;
using storage::HashPrefix;
using storage::Identifier;
using storage::SearchAnswered;
using testing::Test;
using types::Converter;

// The tests only take these, which the service posts from other files, so
// nothing here would make their messages' virtual to_string(), which next<>()
// casts to.
template class msg::Message<DataNotFound>;
template class msg::Message<DataStored>;

namespace {

using NodesUpdated = Recorder::NodesUpdated;
using SeekUpdated = Recorder::SeekUpdated;
using Settings = Service::Settings;

// How long to wait, at most, for the service to serve a list posted, and how
// long between tries. The service takes each list on a thread of its own.
constexpr auto wait_timeout = seconds(30);
constexpr auto retry_interval = milliseconds(5);

// A node whose endpoint the node list may name: an address set aside for
// documentation (RFC 5737), and the SHA-256 of nothing as its id.
constexpr string_view peer_endpoint = "http://192.0.2.7:8080";
constexpr string_view peer_hash =
    "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855";

// The loopback address, at a port the system picks.
Address loopback() {
    return {"127.0.0.1", 0};
}

Identifier hello_id() {
    return {"sha256", hello_hash};
}

// How many hex digits a SHA-256 hash has.
constexpr size_t hash_digits = 64;

// The prefix of hello's hash that the tests search for.
constexpr string_view hello_prefix = "2cf24d";

// Content the store does not hold, whose hash begins as hello's does, so
// that a search for hello's prefix finds it once a peer names it.
Identifier near_hello_id() {
    return {"sha256",
            string(hello_prefix) + string(hash_digits - hello_prefix.size(), 'a')};
}

// Content the store does not hold, far from hello.
Identifier unheld_id() {
    return {"sha256", string(hash_digits, 'f')};
}

// The applications whose pages the service answers, with no file there to
// say otherwise.
const Registry& registry() {
    static const Registry applications("/nosuch", {{"movie", hello_id()}});

    return applications;
}

// A request for target, by method, unsigned, with body, on a connection
// the service closes once it answers.
string request_of(string_view method, string_view target,
                  string_view body = "") {
    return string(method) + " " + string(target)
           + " HTTP/1.1\r\nConnection: close\r\nContent-Length: " + to_string(body.size())
           + "\r\n\r\n" + string(body);
}

string get(string_view target) {
    return request_of("GET", target);
}

// A request for target, by method, unsigned and with no body, carrying
// headers, each ending in CRLF, on a connection the service closes once it
// answers.
string request_with(string_view method, string_view target,
                    string_view headers) {
    return string(method) + " " + string(target) + " HTTP/1.1\r\n"
           + string(headers) + "Connection: close\r\nContent-Length: 0\r\n\r\n";
}

// A PUT of body to a value movie's store keeps, from its page at host,
// unsigned, on a connection the service closes once it answers.
string store_put(string_view host, string_view body) {
    return "PUT /data/store/movie/last HTTP/1.1\r\nHost: " + string(host)
           + "\r\nReferer: http://" + string(host)
           + "/movie/\r\nContent-Type: application/json\r\nConnection: close\r\n"
             "Content-Length: "
           + to_string(body.size()) + "\r\n\r\n" + string(body);
}

// A POST of a bundle body gives, from movie's page, unsigned, on a connection
// the service closes once it answers.
string bundle_post(string_view body) {
    return "POST /data/bundles HTTP/1.1\r\nHost: 127.0.0.1:8080\r\n"
           "Referer: http://127.0.0.1:8080/movie/\r\nContent-Type: application/json\r\n"
           "Connection: close\r\nContent-Length: "
           + to_string(body.size()) + "\r\n\r\n" + string(body);
}

// The port the tests tell the service /config is served on.
constexpr uint16_t config_port = 8'180;

// Whether answer carries the header name, with value.
bool has_header(const string& answer, string_view name, string_view value) {
    return string::npos
           != answer.find("\r\n" + string(name) + ": " + string(value) + "\r\n");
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

// The body the service at address serves at target, once it is expected,
// or the last it served, if it is not by the time the wait ends.
string served_eventually(const Address& address, string_view target,
                         const string& expected) {
    const auto deadline = steady_clock::now() + wait_timeout;
    auto body = body_of(answer_to(address, get(target)));

    while (body != expected && steady_clock::now() < deadline) {
        sleep_for(retry_interval);
        body = body_of(answer_to(address, get(target)));
    }

    return body;
}

// Puts text in store, under its id.
Identifier put_text(const MemorySource& store, string_view text) {
    auto identifier = Identifier::of(Converter::bytes_of(text));

    store.put(identifier, Converter::bytes_of(text));
    return identifier;
}

// Puts a bundle in store of one file, holding text, at path.
Identifier put_file(const MemorySource& store, const string& path,
                    string_view text) {
    return put_text(store, R"({"contents": {")" + path + R"(": {"contents": [")"
                               + put_text(store, text).to_string() + R"("], "sizes": [)"
                               + to_string(text.size()) + "]}}}");
}

// The ids of what the node was asked to look for, as not_found heard them.
vector<string> asked_for(Channel& not_found) {
    vector<string> identifiers;

    while (const auto lacked = not_found.next<DataNotFound>(milliseconds::zero())) {
        identifiers.push_back(lacked->identifier.to_string());
    }

    return identifiers;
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

// Each test has a service, listening on the loopback address, serving a
// store that holds hello, and the node's key, as the node's identity puts
// it there. It keeps what the service logs.
class ServiceTest : public Test {
protected:
    void SetUp() override {
        Logger::remove_all_outputs();
        Logger::add_output(make_unique<LockedOutput>(m_kept));
        m_store->put(hello_id(), Converter::bytes_of(hello));
        m_service = make_unique<Service>(m_identity, registry(), m_store,
                                         m_directory.path(), loopback(), Settings{});
    }

    void TearDown() override {
        m_service.reset();
        Logger::remove_all_outputs();
    }

    [[nodiscard]] const Address& address() const noexcept {
        return m_service->local_address();
    }

    // Stores text before anything is asked of the service.
    [[nodiscard]] Identifier put(string_view text) const {
        return put_text(*m_store, text);
    }

    [[nodiscard]] const Identifier& own_id() const noexcept {
        return m_identity.id();
    }

    // The node list the service names itself in, until it is given another.
    [[nodiscard]] NodeList own_list() const {
        return {own_id(), {"http://localhost:" + to_string(address().port())}};
    }

    // Whether the service signed answer as the node.
    [[nodiscard]] bool is_signed_by_node(const string& answer) const {
        return string::npos != answer.find(";keyid=\"" + own_id().to_string() + "\"");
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

    [[nodiscard]] Service& service() const noexcept {
        return *m_service;
    }

private:
    ScratchDirectory m_directory;
    shared_ptr<MemorySource> m_store = make_shared<MemorySource>();
    NodeIdentity m_identity{m_directory.path() / "node-key.pem", *m_store};
    shared_ptr<KeptLines> m_kept = make_shared<KeptLines>();
    unique_ptr<Service> m_service;
};

} // namespace

TEST_F(ServiceTest, ListensWhereItIsTold) {
    EXPECT_EQ(service().local_address().host(), "127.0.0.1");
    EXPECT_NE(service().local_address().port(), 0);
}

TEST_F(ServiceTest, ServesWhatTheStoreHolds) {
    const auto answer = answer_to(address(), get("/data/" + hello_id().to_string()));

    EXPECT_TRUE(has_status(answer, "200 OK")) << answer;
    EXPECT_TRUE(is_signed_by_node(answer)) << answer;
    EXPECT_EQ(body_of(answer), hello);
}

// Until it is given a node list, it names the node alone, at localhost, the
// port it listens on (HttpApi §10.1).
TEST_F(ServiceTest, ServesItsOwnEndpointAsItsNodeList) {
    const auto answer = answer_to(address(), get("/data/nodes"));

    EXPECT_TRUE(has_status(answer, "200 OK")) << answer;
    EXPECT_TRUE(is_signed_by_node(answer)) << answer;
    EXPECT_EQ(body_of(answer), "{\"nodes\":{\"http://localhost:"
                                   + to_string(address().port()) + "\":\""
                                   + own_id().to_string() + "\"}}");
}

TEST_F(ServiceTest, NamesItsOwnEndpoints) {
    EXPECT_EQ(service().own_endpoints(),
              vector<string>{"http://localhost:" + to_string(address().port())});
}

TEST_F(ServiceTest, ServesEachNodeListPosted) {
    auto nodes = own_list();

    nodes.add(string(peer_endpoint), Identifier("sha256", string(peer_hash)));
    Channel::post(NodesUpdated::name, NodesUpdated{nodes, NodeList()});

    EXPECT_EQ(served_eventually(address(), "/data/nodes", nodes.to_string()), nodes.to_string());

    Channel::post(NodesUpdated::name, NodesUpdated{own_list(), NodeList()});

    EXPECT_EQ(served_eventually(address(), "/data/nodes", own_list().to_string()),
              own_list().to_string());
}

TEST_F(ServiceTest, ServesAnEmptySeekListUntilOneIsPosted) {
    const auto answer = answer_to(address(), get("/data/seek"));

    EXPECT_TRUE(has_status(answer, "200 OK")) << answer;
    EXPECT_TRUE(is_signed_by_node(answer)) << answer;
    EXPECT_EQ(body_of(answer), R"({"data":[],"search":[]})");
}

TEST_F(ServiceTest, ServesEachSeekListPosted) {
    const string hello_sought = R"({"data":["sha256/2cf24dba5fb0a30e26e83b2ac5b9e29e1b161)"
                                R"(e5c1fa7425e73043362938b9824"],"search":["2cf2"]})";
    const string nothing_sought = R"({"data":[],"search":[]})";

    Channel::post(SeekUpdated::name,
                  SeekUpdated{SeekList({hello_id()}, {HashPrefix::parse("2cf2")})});

    EXPECT_EQ(served_eventually(address(), "/data/seek", hello_sought), hello_sought);

    Channel::post(SeekUpdated::name, SeekUpdated{SeekList()});

    EXPECT_EQ(served_eventually(address(), "/data/seek", nothing_sought), nothing_sought);
}

// A search is answered from what the store holds (HttpApi §6.1).
TEST_F(ServiceTest, AnswersSearchesFromTheStore) {
    const auto answer = answer_to(address(), get("/data/search/2cf24d"));

    EXPECT_TRUE(has_status(answer, "200 OK")) << answer;
    EXPECT_TRUE(is_signed_by_node(answer)) << answer;
    EXPECT_EQ(body_of(answer), R"({"results":[")" + hello_id().to_string() + R"("]})");
}

// Any client may have it check signed content (HttpApi §11.5), which hello is
// not.
TEST_F(ServiceTest, ChecksSignedContentTheStoreHolds) {
    const auto answer = answer_to(address(), get("/data/signed/" + hello_id().to_string()));

    EXPECT_TRUE(has_status(answer, "400 Bad Request")) << answer;
    EXPECT_TRUE(is_signed_by_node(answer)) << answer;
    EXPECT_NE(string::npos, body_of(answer).find("unusable-bundle")) << answer;
}

// The tests' connections come from the loopback address (HttpApi §2.4).
TEST_F(ServiceTest, TellsAPageItsClientIsLocal) {
    const auto answer = answer_to(
        address(), request_with("GET", "/data/client",
                                "Host: localhost:8080\r\n"
                                "Referer: http://localhost:8080/movie/\r\n"));

    EXPECT_TRUE(has_status(answer, "200 OK")) << answer;
    EXPECT_TRUE(is_signed_by_node(answer)) << answer;
    EXPECT_EQ(body_of(answer), R"({"local":true})");
}

TEST_F(ServiceTest, RefusesAndLogsAClientQuestionFromNoPage) {
    Logger::reset_levels(Logger::Level::Warning);

    const auto answer = answer_to(address(), get("/data/client"));

    EXPECT_TRUE(has_status(answer, "403 Forbidden")) << answer;
    EXPECT_TRUE(is_signed_by_node(answer)) << answer;
    EXPECT_TRUE(logged("Refused GET /data/client from 127.0.0.1:")) << log_text();
    EXPECT_TRUE(logged(": This is served only to this node's own pages: The request carries no "
                       "Referer."))
        << log_text();
}

// A browser signs nothing, so an application's page need not, and each answer
// is signed as any other is (HttpApi §13.3).
TEST_F(ServiceTest, KeepsAnApplicationsValuesForItsPages) {
    const auto written = answer_to(address(), store_put("127.0.0.1:8080", "[1, 2]"));
    const auto read =
        answer_to(address(), request_with("GET", "/data/store/movie/last",
                                          "Host: 127.0.0.1:8080\r\n"
                                          "Referer: http://127.0.0.1:8080/movie/\r\n"));
    const auto refused = answer_to(address(), get("/data/store/movie/last"));

    EXPECT_TRUE(has_status(written, "201 Created")) << written;
    EXPECT_TRUE(is_signed_by_node(written)) << written;
    EXPECT_TRUE(has_status(read, "200 OK")) << read;
    EXPECT_TRUE(is_signed_by_node(read)) << read;
    EXPECT_EQ(body_of(read), "[1,2]");
    EXPECT_TRUE(has_status(refused, "403 Forbidden")) << refused;
    EXPECT_TRUE(is_signed_by_node(refused)) << refused;
}

// Its limit, and the hosts a page may change it at.
TEST_F(ServiceTest, KeepsApplicationsValuesAsItsSettingsSay) {
    const ScratchDirectory directory;
    const auto store = make_shared<MemorySource>();
    const NodeIdentity identity(directory.path() / "node-key.pem", *store);
    const string small = R"({"application":"movie","values":{"last":1}})";
    Settings settings;

    settings.max_application_store_bytes = small.size();
    settings.hosts = {"*.example"};

    const Service service(identity, registry(), store, directory.path(), loopback(), settings);
    const auto& service_address = service.local_address();

    EXPECT_TRUE(has_status(answer_to(service_address, store_put("node.example", "1")),
                           "201 Created"));
    EXPECT_TRUE(has_status(answer_to(service_address, store_put("node.example", "10")),
                           "413 Payload Too Large"));
    EXPECT_TRUE(has_status(answer_to(service_address, store_put("node.elsewhere", "1")),
                           "403 Forbidden"));
}

// It is posted as this node's own, so that it is pushed (HttpApi §12.3).
TEST_F(ServiceTest, StoresABundleAPageWrote) {
    const string bundle = R"({"contents":{}})";
    const auto identifier = Identifier::of(Converter::bytes_of(bundle));
    Channel stored(DataStored::name);

    const auto made = answer_to(address(), bundle_post(R"({"bundle": {"contents": {}}})"));

    EXPECT_TRUE(has_status(made, "201 Created")) << made;
    EXPECT_TRUE(is_signed_by_node(made)) << made;
    EXPECT_EQ(body_of(made), R"({"bundle":")" + identifier.to_string() + R"("})");
    EXPECT_EQ(body_of(answer_to(address(), get("/data/" + identifier.to_string()))), bundle);

    const auto posted = stored.next<DataStored>(wait_timeout);

    EXPECT_EQ(posted ? string(*posted) : "",
              string(DataStored{identifier, own_id(), bundle.size()}));
}

// A request to make a bundle may be larger than an object, up to a limit of
// its own, and the bundle stored no larger than one (HttpApi §21).
TEST_F(ServiceTest, MakesBundlesAsItsSettingsSay) {
    const ScratchDirectory directory;
    const auto store = make_shared<MemorySource>();
    const NodeIdentity identity(directory.path() / "node-key.pem", *store);
    const string largest = R"({"bundle": {"contents": {}}})";
    const string too_large_an_object = R"({"bundle":{"contents":"abcdefgh"}})";
    Settings settings;

    settings.max_object_bytes = string_view(R"({"contents":{}})").size();
    settings.max_bundles_request_bytes = too_large_an_object.size();

    const Service service(identity, registry(), store, directory.path(), loopback(), settings);
    const auto& service_address = service.local_address();

    EXPECT_TRUE(has_status(answer_to(service_address, bundle_post(largest)), "201 Created"));
    EXPECT_TRUE(has_status(answer_to(service_address, bundle_post(too_large_an_object)),
                           "400 Bad Request"));
    EXPECT_TRUE(has_status(answer_to(service_address, bundle_post(too_large_an_object + " ")),
                           "413 Payload Too Large"));
}

// What a peer names for a search, as it answers one or names what it holds
// that the seek list's search matches, is listed by a later search, best
// first (HttpApi §6, §10.7.2).
TEST_F(ServiceTest, AddsWhatPeersNameToItsSearches) {
    const auto expected = R"({"results":[")" + near_hello_id().to_string() + R"(",")"
                          + hello_id().to_string() + R"("]})";

    // Asked first, so that the answer kept is of what the store holds.
    EXPECT_EQ(body_of(answer_to(address(), get("/data/search/2cf24d"))),
              R"({"results":[")" + hello_id().to_string() + R"("]})");

    Channel::post(SearchAnswered::name,
                  SearchAnswered{
                      HashPrefix::parse("2cf24d"),
                      Identifier("sha256", string(peer_hash)),
                      {near_hello_id()},
                  });

    EXPECT_EQ(served_eventually(address(), "/data/search/2cf24d", expected), expected);
}

// A client asking for content the node will look for is told to retry after
// network.retry_after_seconds (HttpApi §5.2).
TEST_F(ServiceTest, TellsClientsToRetryAfterItsSetting) {
    const ScratchDirectory directory;
    const auto store = make_shared<MemorySource>();
    const NodeIdentity identity(directory.path() / "node-key.pem", *store);
    constexpr auto retry_after = seconds(7);
    Settings settings;

    settings.retry_after_ms = retry_after;
    settings.app_wait_ms = Service::Milliseconds::zero();

    const Service looking(identity, registry(), store, directory.path(), loopback(), settings);

    for (const auto* const path : {"/data/", "/data/signed/"}) {
        const auto answer =
            answer_to(looking.local_address(), get(path + unheld_id().to_string()));

        EXPECT_TRUE(has_status(answer, "503 Service Unavailable")) << answer;
        EXPECT_NE(string::npos, answer.find("Retry-After: 7\r\n")) << answer;
    }
}

// A body larger than storage.max_object_bytes is refused unread, before it
// reaches a handler (HttpApi §7.1).
TEST_F(ServiceTest, RefusesBodiesLargerThanItsSetting) {
    const ScratchDirectory directory;
    const auto store = make_shared<MemorySource>();
    const NodeIdentity identity(directory.path() / "node-key.pem", *store);
    const auto hello_put = request_of("PUT", "/data/" + hello_id().to_string(), hello);
    Settings settings;

    settings.max_object_bytes = string_view(hello).size() - 1;

    const Service cramped(identity, registry(), store, directory.path(), loopback(), settings);
    const auto refused = answer_to(cramped.local_address(), hello_put);

    EXPECT_TRUE(has_status(refused, "413 Payload Too Large")) << refused;
    EXPECT_TRUE(has_status(answer_to(address(), hello_put), "401 Unauthorized"));
}

// Content whose search is held off is not looked for (HttpApi §5.3).
TEST_F(ServiceTest, AnswersNotFoundWhileTheSearchIsHeldOff) {
    const ScratchDirectory directory;
    const auto store = make_shared<MemorySource>();
    const NodeIdentity identity(directory.path() / "node-key.pem", *store);
    Settings settings;

    settings.is_held_off = [](const Identifier& identifier) {
        return identifier == unheld_id();
    };

    const Service held_off(identity, registry(), store, directory.path(), loopback(), settings);
    const auto answer = answer_to(held_off.local_address(),
                                  get("/data/" + unheld_id().to_string()));

    EXPECT_TRUE(has_status(answer, "404 Not Found")) << answer;
}

// An unsigned upload, or list, is refused (HandshakeProtocol §2.1).
TEST_F(ServiceTest, RefusesUnsignedUploadsAndLists) {
    const vector<string> uploads = {
        request_of("PUT", "/data/" + hello_id().to_string(), hello),
        request_of("POST", "/data/nodes", own_list().to_string()),
        request_of("POST", "/data/seek", R"({"data":[],"search":[]})"),
        request_of("POST", "/data/search/2cf2", R"({"results":[]})"),
    };

    for (const auto& upload : uploads) {
        const auto answer = answer_to(address(), upload);

        EXPECT_TRUE(has_status(answer, "401 Unauthorized")) << upload << answer;
        EXPECT_TRUE(is_signed_by_node(answer)) << upload << answer;
    }
}

// An unsigned write to what takes none is told so, not to sign it: a
// browser's sign-in, an endpoint this node lacks, is one.
TEST_F(ServiceTest, UnsignedWritesToWhatTakesNoneAreNotAskedForASignature) {
    const vector<pair<string, string>> writes = {
        {request_of("POST", "/data/session", "{}"), "404 Not Found"},
        {request_of("POST", "/data/users", "{}"), "404 Not Found"},
        {request_of("PUT", "/data/trust/" + hello_id().to_string(), "{}"), "404 Not Found"},
        {request_of("POST", "/data/signed", "{}"), "404 Not Found"},
        {request_of("POST", "/data/" + hello_id().to_string(), hello), "405 Method Not Allowed"},
        {request_of("POST", "/data/client", "{}"), "405 Method Not Allowed"},
        {request_of("PUT", "/movie/index.html", hello), "405 Method Not Allowed"},
    };

    for (const auto& [write, status] : writes) {
        const auto answer = answer_to(address(), write);

        EXPECT_TRUE(has_status(answer, status)) << write << answer;
        EXPECT_TRUE(is_signed_by_node(answer)) << write << answer;
    }
}

// Until it is told where /config is, nothing is served beneath it.
TEST_F(ServiceTest, ServesNothingBeneathConfigUntilToldItsPort) {
    for (const auto* const target : {"/config", "/config/", "/config/api"}) {
        const auto answer = answer_to(address(), get(target));

        EXPECT_TRUE(has_status(answer, "404 Not Found")) << target << answer;
        EXPECT_NE(string::npos, body_of(answer).find("No resource exists at this path."))
            << target << answer;
    }
}

// A page of /config, typed or bookmarked on the main port, is sent to
// /config's port, at the host the request named, or at the address /config
// listens at when it names none (HttpApi §2.3).
TEST_F(ServiceTest, SendsAConfigPageToConfigsPortAtTheHostNamed) {
    const vector<pair<string, string>> hosts = {
        {"Host: localhost:8080\r\n", "http://localhost:8180"},
        {"Host: 127.0.0.1:8080\r\n", "http://127.0.0.1:8180"},
        {"Host: LocalHost\r\n", "http://localhost:8180"},
        {"Host: [::1]:8080\r\n", "http://[::1]:8180"},
        {"Host: [::1\r\n", "http://127.0.0.1:8180"},
        {"", "http://127.0.0.1:8180"},
    };

    service().set_config_port(config_port);

    for (const auto& [host, origin] : hosts) {
        const auto answer = answer_to(address(), request_with("GET", "/config/", host));

        EXPECT_TRUE(has_status(answer, "302 Found")) << host << answer;
        EXPECT_TRUE(has_header(answer, "Location", origin + "/config/")) << host << answer;
        EXPECT_TRUE(is_signed_by_node(answer)) << host << answer;
        EXPECT_EQ(string::npos, answer.find("WWW-Authenticate")) << host << answer;
    }
}

// Each page of /config is sent to the same path on /config's port, its query
// kept.
TEST_F(ServiceTest, SendsEachConfigPageToItsPathOnConfigsPort) {
    const vector<string> targets = {
        "/config",
        "/config/",
        "/config/index.html",
        "/config/%61pis",
        "/config/?section=node",
    };

    service().set_config_port(config_port);

    for (const auto& target : targets) {
        const auto answer = answer_to(address(),
                                      request_with("GET", target, "Host: localhost:8080\r\n"));

        EXPECT_TRUE(has_status(answer, "302 Found")) << target << answer;
        EXPECT_TRUE(has_header(answer, "Location", "http://localhost:8180" + target))
            << target << answer;
    }
}

// Whatever else is asked beneath /config on the main port is 404, naming
// where /config is, whatever credential or signature it carries, or none
// (HttpApi §2.3).
TEST_F(ServiceTest, AnswersAnythingElseBeneathConfigWithWhereItIs) {
    const vector<pair<string, string>> requests = {
        {"GET", "/config/api"},
        {"GET", "/config/api/"},
        {"GET", "/config/api/node"},
        {"GET", "/config/api?x=1"},
        {"GET", "/config/%61pi/node"},
        {"POST", "/config/api/connections"},
        {"DELETE", "/config/api/applications/wiki"},
        {"POST", "/config/"},
        {"PUT", "/config/index.html"},
    };

    service().set_config_port(config_port);

    for (const auto& [method, target] : requests) {
        const auto answer = answer_to(
            address(), request_with(method, target,
                                    "Host: localhost:8080\r\n"
                                    "Authorization: Basic YWRtaW46c2VjcmV0\r\n"));

        EXPECT_TRUE(has_status(answer, "404 Not Found")) << method << target << answer;
        EXPECT_NE(string::npos,
                  body_of(answer).find("/config is served on port 8180, at http://localhost:8180"
                                       + target))
            << method << target << answer;
        EXPECT_TRUE(is_signed_by_node(answer)) << method << target << answer;
        EXPECT_EQ(string::npos, answer.find("WWW-Authenticate")) << answer;
    }
}

// The answer to a HEAD has no body, and is signed as having none.
TEST_F(ServiceTest, AnswersAHeadBeneathConfigWithNotFound) {
    service().set_config_port(config_port);

    const auto answer = answer_to(address(), request_of("HEAD", "/config/"));

    EXPECT_TRUE(has_status(answer, "404 Not Found")) << answer;
    EXPECT_TRUE(is_signed_by_node(answer)) << answer;
    EXPECT_EQ(body_of(answer), "");
}

// Told /config's port, it serves what it did elsewhere.
TEST_F(ServiceTest, ServesOtherPathsAsBeforeOnceToldConfigsPort) {
    service().set_config_port(config_port);

    const auto nodes = answer_to(address(), get("/data/nodes"));
    const auto configuration = answer_to(address(), get("/configuration"));

    EXPECT_TRUE(has_status(nodes, "200 OK")) << nodes;
    EXPECT_EQ(body_of(nodes), own_list().to_string());
    EXPECT_TRUE(has_status(configuration, "404 Not Found")) << configuration;
    EXPECT_NE(string::npos,
              body_of(configuration).find("No application has a file at this path."))
        << configuration;
}

TEST_F(ServiceTest, RefusesAConfigPortOfZero) {
    EXPECT_THROW(service().set_config_port(0), invalid_argument);
}

// What is posted under a list's name that is not one is logged, and the
// lists posted after it are still served.
TEST_F(ServiceTest, LogsWhatIsNotAList) {
    auto nodes = own_list();

    nodes.add(string(peer_endpoint), Identifier("sha256", string(peer_hash)));
    Logger::reset_levels(Logger::Level::Warning);
    Channel::post(NodesUpdated::name, string("not a list"));
    Channel::post(NodesUpdated::name, NodesUpdated{nodes, NodeList()});

    EXPECT_EQ(served_eventually(address(), "/data/nodes", nodes.to_string()), nodes.to_string());
    EXPECT_TRUE(logged("Not a list the web server serves: not a list")) << log_text();
}

// A client that connects and sends nothing does not keep the service from
// stopping.
TEST_F(ServiceTest, StopsWithinFiveSecondsWithAClientConnected) {
    constexpr auto most = seconds(5);
    const auto client = connect_when_listening(address());

    client->send_all("GET /data/");

    const auto stopping = steady_clock::now();

    stop();

    EXPECT_LT(steady_clock::now() - stopping, most);
}

TEST_F(ServiceTest, ServesAFileOfABundle) {
    const auto bundle = put(R"({"contents": {"hello.txt": {"contents": [")" + hello_id().to_string()
                            + R"("], "sizes": [5]}}})");

    const auto answer =
        answer_to(address(), get("/data/" + bundle.to_string() + "/hello.txt"));

    EXPECT_TRUE(has_status(answer, "200 OK")) << answer;
    EXPECT_TRUE(has_header(answer, "Content-Length", "5")) << answer;
    EXPECT_TRUE(has_header(answer, "Content-Type", "text/plain")) << answer;
    EXPECT_TRUE(has_header(answer, "Content-Security-Policy", "sandbox")) << answer;
    EXPECT_TRUE(is_signed_by_node(answer)) << answer;
    EXPECT_EQ(body_of(answer), hello);
}

TEST_F(ServiceTest, ListsItsApplicationsToItsOwnPages) {
    const auto listed =
        answer_to(address(), request_with("GET", "/data/applications",
                                          "Host: 127.0.0.1:8080\r\n"
                                          "Referer: http://127.0.0.1:8080/movie/\r\n"));
    const auto refused = answer_to(address(), get("/data/applications"));

    EXPECT_TRUE(has_status(listed, "200 OK")) << listed;
    EXPECT_TRUE(is_signed_by_node(listed)) << listed;
    EXPECT_EQ(body_of(listed), R"({"applications":{"movie":")" + hello_id().to_string()
                                   + R"("},"trusted":["movie"]})");
    EXPECT_TRUE(has_status(refused, "403 Forbidden")) << refused;
}

// A request that waits for a bundle the store lacks, as it does for up to 10
// seconds, does not keep the service from stopping.
TEST_F(ServiceTest, StopsWithinFiveSecondsWithARequestWaitingForABundle) {
    constexpr auto most = seconds(5);
    Channel not_found(DataNotFound::name);
    const auto client = connect_when_listening(address());

    client->send_all(get("/data/" + unheld_id().to_string() + "/"));
    ASSERT_TRUE(not_found.next<DataNotFound>(wait_timeout).has_value());

    const auto stopping = steady_clock::now();

    stop();

    EXPECT_LT(steady_clock::now() - stopping, most);
}

// An application is served at its name, whatever its case, and the root
// application at each path that names no other (HttpApi §13).
TEST_F(ServiceTest, ServesApplicationsAtTheirPaths) {
    const ScratchDirectory directory;
    const auto store = make_shared<MemorySource>();
    const NodeIdentity identity(directory.path() / "node-key.pem", *store);
    const Registry applications(
        directory.path(), {
                              {"/", put_file(*store, "index.html", "the root")},
                              {"movie", put_file(*store, "index.html", "the movies")},
                          });
    const Service service(identity, applications, store, directory.path(), loopback(),
                          Settings{});
    const auto& service_address = service.local_address();
    const auto root = answer_to(service_address, get("/"));
    const auto movie = answer_to(service_address, get("/MOVIE/?play=1"));
    const auto moved = answer_to(service_address, get("/movie"));
    const auto missing = answer_to(service_address, get("/nosuch/"));

    EXPECT_TRUE(has_status(root, "200 OK")) << root;
    EXPECT_TRUE(has_header(root, "Content-Type", "text/html")) << root;
    EXPECT_NE(string::npos, root.find(";keyid=\"" + identity.id().to_string() + "\""))
        << root;
    EXPECT_EQ(body_of(root), "the root");
    EXPECT_TRUE(has_status(movie, "200 OK")) << movie;
    EXPECT_EQ(body_of(movie), "the movies");
    EXPECT_TRUE(has_status(moved, "302 Found")) << moved;
    EXPECT_TRUE(has_header(moved, "Location", "/movie/")) << moved;
    EXPECT_TRUE(has_status(missing, "404 Not Found")) << missing;
}

// Whatever the root application holds beneath a reserved name, however the
// name is spelled (HttpApi §2, §14).
TEST_F(ServiceTest, ServesNoApplicationBeneathAReservedName) {
    const ScratchDirectory directory;
    const auto store = make_shared<MemorySource>();
    const NodeIdentity identity(directory.path() / "node-key.pem", *store);

    for (const auto* const path : {
             "data/nosuch",
             "DATA/nosuch",
             "%64ata/nosuch",
             "web/index.html",
             "chaos/index.html",
             "config/index.html",
             "CONFIG/index.html",
         }) {
        const auto file = Url::decode(path, Url::EncodeContext::UriComponent);
        const Registry applications(directory.path(),
                                    {{"/", put_file(*store, file, "the root's")}});
        const Service service(identity, applications, store, directory.path(), loopback(),
                              Settings{});
        const auto answer = answer_to(service.local_address(), get("/" + string(path)));

        EXPECT_TRUE(has_status(answer, "404 Not Found")) << path << answer;
    }
}

// Whether it is an application's bundle or one in /data, it waits for what it
// lacks no longer than its settings say, and asks for no more of a file's
// parts than they do.
TEST_F(ServiceTest, ReadsBundlesAsItsSettingsSay) {
    constexpr auto most = seconds(5);
    const ScratchDirectory directory;
    const auto store = make_shared<MemorySource>();
    const NodeIdentity identity(directory.path() / "node-key.pem", *store);
    const auto first = "sha256/" + string(hash_digits, '1');
    const auto second = "sha256/" + string(hash_digits, '2');
    const auto third = "sha256/" + string(hash_digits, '3');
    const auto bundle = put_text(*store, R"({"contents": {"index.html": {"contents": [")" + first
                                             + R"(", ")" + second + R"(", ")" + third
                                             + R"("], "sizes": [1, 1, 1]}}})");
    const Registry applications(directory.path(), {{"movie", bundle}});
    Settings settings;

    settings.app_wait_ms = Service::Milliseconds::zero();
    settings.read_ahead_parts = 1;

    const Service service(identity, applications, store, directory.path(), loopback(), settings);

    for (const auto& target :
         {string("/movie/"), "/data/" + bundle.to_string() + "/index.html"}) {
        Channel not_found(DataNotFound::name);
        const auto asked = steady_clock::now();
        const auto answer = answer_to(service.local_address(), get(target));

        EXPECT_LT(steady_clock::now() - asked, most) << target;
        EXPECT_TRUE(has_status(answer, "503 Service Unavailable")) << target << answer;
        EXPECT_EQ(asked_for(not_found), (vector<string>{first, second})) << target;
    }
}

TEST_F(ServiceTest, RefusesToKeepNoBundlesInMemory) {
    const ScratchDirectory directory;
    const auto store = make_shared<MemorySource>();
    const NodeIdentity identity(directory.path() / "node-key.pem", *store);
    Settings settings;

    settings.max_cached_bundles = 0;

    EXPECT_THROW(const Service refused(identity, registry(), store, directory.path(), loopback(),
                                       settings),
                 invalid_argument);
}

TEST_F(ServiceTest, RefusesASearchCacheTtlOfZero) {
    const ScratchDirectory directory;
    const auto store = make_shared<MemorySource>();
    const NodeIdentity identity(directory.path() / "node-key.pem", *store);
    Settings settings;

    settings.search_cache_ttl_ms = Service::Milliseconds::zero();

    EXPECT_THROW(const Service refused(identity, registry(), store, directory.path(), loopback(),
                                       settings),
                 invalid_argument);
}

TEST_F(ServiceTest, RefusesTooFewProvisionalTrustAttempts) {
    const ScratchDirectory directory;
    const auto store = make_shared<MemorySource>();
    const NodeIdentity identity(directory.path() / "node-key.pem", *store);
    Settings settings;

    settings.provisional_trust_attempts = 1;

    EXPECT_THROW(const Service refused(identity, registry(), store, directory.path(), loopback(),
                                       settings),
                 invalid_argument);
}

TEST_F(ServiceTest, RefusesToTrackNoSigners) {
    const ScratchDirectory directory;
    const auto store = make_shared<MemorySource>();
    const NodeIdentity identity(directory.path() / "node-key.pem", *store);
    Settings settings;

    settings.max_tracked_signers = 0;

    EXPECT_THROW(const Service refused(identity, registry(), store, directory.path(), loopback(),
                                       settings),
                 invalid_argument);
}

// Another service cannot listen where one listens. Linux lets two sockets
// bind one port, as SO_REUSEADDR asks, until one listens.
TEST_F(ServiceTest, RefusesAnAddressInUse) {
    const ScratchDirectory directory;
    const auto store = make_shared<MemorySource>();
    const NodeIdentity identity(directory.path() / "node-key.pem", *store);

    (void)connect_when_listening(address());

    EXPECT_THROW(const Service second(identity, registry(), store, directory.path(), address(),
                                      Settings{}),
                 system_error);
}
