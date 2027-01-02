#include <gtest/gtest.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <csignal>
#include <cstddef>
#include <cstdlib>
#include <fcntl.h>
#include <filesystem>
#include <future>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <unistd.h>
#include <utility>
#include <vector>

#include <miniz.h>
#include <miniz_zip.h>

#include "app/Shipped.hpp"
#include "backup/ExpandedBackups.hpp"
#include "backup/JobsFile.hpp"
#include "eviction/Evictor.hpp"
#include "http/Response.hpp"
#include "http/ResponseCode.hpp"
#include "identity/BackupSecret.hpp"
#include "identity/MessageSigner.hpp"
#include "identity/NodeIdentity.hpp"
#include "io/ExtendedAttributes.hpp"
#include "io/tests/Fixtures.hpp"
#include "logger/ILogOutput.hpp"
#include "logger/Logger.hpp"
#include "msg/Channel.hpp"
#include "msg/Message.hpp"
#include "net/Address.hpp"
#include "net/ISocket.hpp"
#include "net/tests/Fixtures.hpp"
#include "node/Node.hpp"
#include "node/SettingsFile.hpp"
#include "peer/Connections.hpp"
#include "peer/tests/Fixtures.hpp"
#include "storage/ArchiveSource.hpp"
#include "storage/DataNotFound.hpp"
#include "storage/DataStored.hpp"
#include "storage/Identifier.hpp"
#include "storage/Zlib.hpp"
#include "storage/tests/Fixtures.hpp"
#include "types/Converter.hpp"
#include "types/Json.hpp"

using app::Shipped;
using backup::ExpandedBackups;
using backup::JobsFile;
using eviction::Evictor;
using fixtures::answer_to;
using fixtures::connect_when_listening;
using fixtures::MemorySource;
using fixtures::own_address;
using fixtures::read_file;
using fixtures::read_request;
using fixtures::write_file;
using http::Response;
using http::ResponseCode;
using identity::BackupSecret;
using identity::MessageSigner;
using identity::NodeIdentity;
using io::ExtendedAttributes;
using logger::ILogOutput;
using logger::Logger;
using msg::Channel;
using net::Address;
using net::ISocket;
using node::Node;
using node::SettingsFile;
using peer::Connections;
using std::any_of;
using std::array;
using std::async;
using std::byte;
using std::error_code;
using std::future_status;
using std::getenv;
using std::inserter;
using std::invalid_argument;
using std::launch;
using std::make_shared;
using std::make_unique;
using std::map;
using std::mutex;
using std::nullopt;
using std::optional;
using std::pair;
using std::random_device;
using std::runtime_error;
using std::scoped_lock;
using std::shared_ptr;
using std::size_t;
using std::stoul;
using std::string;
using std::string_view;
using std::system_error;
using std::to_string;
using std::transform;
using std::unique_ptr;
using std::vector;
using std::chrono::milliseconds;
using std::chrono::seconds;
using std::chrono::steady_clock;
using std::filesystem::create_directories;
using std::filesystem::create_directory_symlink;
using std::filesystem::exists;
using std::filesystem::is_directory;
using std::filesystem::is_regular_file;
using std::filesystem::path;
using std::filesystem::permissions;
using std::filesystem::perms;
using std::filesystem::remove_all;
using std::filesystem::status;
using std::filesystem::temp_directory_path;
using std::this_thread::sleep_for;
using storage::ArchiveSource;
using storage::DataNotFound;
using storage::DataStored;
using storage::Identifier;
using storage::Zlib;
using testing::Test;
using testing::UnitTest;
using types::Converter;
using types::Json;

// The tests only take these, which the node posts from other files, so
// nothing here would make their messages' virtual to_string(), which next<>()
// casts to.
template class msg::Message<DataNotFound>;
template class msg::Message<Evictor::Candidates>;
template class msg::Message<Connections::PeersConnected>;

namespace {

// "hello", and its SHA-256 digest, as `shasum -a 256` gives it.
constexpr auto hello = "hello";
constexpr auto hello_hash = "2cf24dba5fb0a30e26e83b2ac5b9e29e1b161e5c1fa7425e73043362938b9824";

// RFC 8032 §7.1 TEST 2's key, as Python's cryptography package writes it,
// with its public key and the SHA-256 of that, its id, as in
// identity/tests/TestNodeIdentity.cpp.
constexpr auto python_private_pem =
    "-----BEGIN PRIVATE KEY-----\n"
    "MC4CAQAwBQYDK2VwBCIEIEzNCJso/5banbbDRuwRTg9bijGfNaumJNqM9u1PuKb7\n"
    "-----END PRIVATE KEY-----\n";
constexpr auto python_public_pem =
    "-----BEGIN PUBLIC KEY-----\n"
    "MCowBQYDK2VwAyEAPUAXw+hDiVqStwqnTRt+vJyYLM8uxJaMwM1V8Sr0Zgw=\n"
    "-----END PUBLIC KEY-----\n";
constexpr auto python_hash = "bf019c455f05e75ce74ca02a55a4b88bab561f85a76555d8281a79f7c2985233";

// A request for hello, signed as storage asks, by any signature, on a
// connection the node closes once it answers.
string get_hello() {
    return string("GET /data/sha256/") + hello_hash + " HTTP/1.1\r\nConnection: close\r\n\r\n";
}

// A GET of target, unsigned, on a connection the node closes once it answers.
string get(const string& target) {
    return "GET " + target + " HTTP/1.1\r\nConnection: close\r\n\r\n";
}

// The bundle of the application the node ships that is served at name.
Identifier shipped_bundle(const string& name) {
    return Shipped().bundles().at(name);
}

// How long to wait, at most, for the node to log a line, and how long between
// looks.
constexpr auto log_timeout = seconds(30);
constexpr auto retry_interval = milliseconds(5);

// A directory of the running test's own, made under the system's directory
// for temporary files, and removed with all it holds when this is destroyed.
// Its name holds the test's and a random number, so that two runs of the
// tests at once do not share one.
class ScratchDirectory {
public:
    ScratchDirectory();
    ~ScratchDirectory();

    [[nodiscard]] const path& directory() const noexcept;

    ScratchDirectory(const ScratchDirectory&) = delete;
    ScratchDirectory& operator=(const ScratchDirectory&) = delete;
    ScratchDirectory(ScratchDirectory&&) = delete;
    ScratchDirectory& operator=(ScratchDirectory&&) = delete;

private:
    path m_path;
};

ScratchDirectory::ScratchDirectory() {
    const auto* const test = UnitTest::GetInstance()->current_test_info();
    random_device random;

    m_path = temp_directory_path()
             / (string("libranet-") + test->test_suite_name() + "-" + test->name() + "-"
                + to_string(random()));
    create_directories(m_path);
}

ScratchDirectory::~ScratchDirectory() {
    error_code error;

    remove_all(m_path, error);
}

const path& ScratchDirectory::directory() const noexcept {
    return m_path;
}

// An environment variable set, or unset, as a test needs it, and as it was
// once the test ends. Tests set them before making a node, while no other
// thread runs.
class ScopedVariable {
public:
    ScopedVariable(string name, const optional<string>& value);
    ~ScopedVariable();

    ScopedVariable(const ScopedVariable&) = delete;
    ScopedVariable& operator=(const ScopedVariable&) = delete;
    ScopedVariable(ScopedVariable&&) = delete;
    ScopedVariable& operator=(ScopedVariable&&) = delete;

private:
    string m_name;
    optional<string> m_previous;

    void _set(const optional<string>& value) const;
};

ScopedVariable::ScopedVariable(string name, const optional<string>& value)
    : m_name(std::move(name)) {
    // NOLINTNEXTLINE(concurrency-mt-unsafe)
    const char* const previous = getenv(m_name.c_str());

    if (nullptr != previous) {
        m_previous = previous;
    }

    _set(value);
}

ScopedVariable::~ScopedVariable() {
    _set(m_previous);
}

void ScopedVariable::_set(const optional<string>& value) const {
    if (value.has_value()) {
        // NOLINTNEXTLINE(concurrency-mt-unsafe)
        (void)::setenv(m_name.c_str(), value->c_str(), 1);
    } else {
        // NOLINTNEXTLINE(concurrency-mt-unsafe)
        (void)::unsetenv(m_name.c_str());
    }
}

// Settings the node cannot use, each a name and a value.
constexpr array unusable_settings{
    pair{"backup.excluded_xattrs", "user.*"},
    pair{"backup.excluded_xattrs", R"(["user.\0x"])"},
    pair{"backup.interval_seconds", "0"},
    pair{"backup.restore_resume_seconds", "-1"},
    pair{"backup.restore_stall_seconds", "0"},
    pair{"backup.storage_stall_seconds", "0"},
    pair{"network.listen_port", "x"},
    pair{"network.listen_port", "65536"},
    pair{"network.listen_port", "-1"},
    pair{"network.listen_port", "80.0"},
    pair{"network.listen_port", "123456"},
    pair{"network.listen_port", "''"},
    pair{"network.listen_port", "[80, 81]"},
    pair{"network.config_port", "x"},
    pair{"network.config_port", "65536"},
    pair{"network.config_port", "-1"},
    pair{"network.config_hosts", "localhost"},
    pair{"network.config_hosts", R"(["local\0host"])"},
    pair{"network.listen_address", "[a, b]"},
    pair{"logging.level", "LOUD"},
    pair{"logging.level", "info"},
    pair{"logging.info_files", "peer/"},
    pair{"logging.debug_files", "peer/"},
    pair{"logging.debug_files", "['']"},
    pair{"storage.data_dir", "''"},
    pair{"network.retry_after_seconds", "1.5"},
    pair{"network.retry_after_seconds", "-1"},
    pair{"network.app_wait_seconds", "-1"},
    pair{"network.dial_report_seconds", "-1"},
    pair{"network.read_ahead_parts", "-1"},
    pair{"network.max_incoming_connections", "0"},
    pair{"network.idle_timeout_seconds", "0"},
    pair{"network.max_connections_per_address", "0"},
    pair{"network.header_timeout_seconds", "0"},
    pair{"network.min_bytes_per_second", "0"},
    pair{"network.slow_grace_seconds", "0"},
    pair{"network.max_header_bytes", "0"},
    pair{"network.listen_backlog", "0"},
    pair{"network.listen_backlog", "2147483648"},
    pair{"peers.min_outgoing_connections", "0"},
    pair{"peers.min_outgoing_connections", "17"},
    pair{"peers.bucket_prefix_bits", "17"},
    pair{"peers.min_neighborhood_connections", "17"},
    pair{"peers.neighborhood_prefix_bits", "0"},
    pair{"peers.connect_timeout_seconds", "0"},
    pair{"peers.request_timeout_seconds", "x"},
    pair{"peers.retry_delay_seconds", "-1"},
    pair{"peers.turned_away_rest_seconds", ".nan"},
    pair{"peers.seek_refresh_seconds", "60"},
    pair{"peers.search_passes", "1"},
    pair{"peers.search_relays", "-1"},
    pair{"peers.failed_search_hold_seconds", "10"},
    pair{"peers.next_peer_delay_seconds", "0"},
    pair{"peers.max_peer_wait_seconds", "0"},
    pair{"peers.broadcast_hold_seconds", "0.0001"},
    pair{"peers.search_workers", "0"},
    pair{"peers.check_interval_seconds", "0"},
    pair{"peers.pipeline_depth", "0"},
    pair{"peers.seed_file", "''"},
    pair{"storage.archives", "objects.zip"},
    pair{"storage.min_free_bytes", "-1"},
    pair{"storage.max_storage_bytes", "99999999999999999999999"},
    pair{"storage.max_hand_offs", "0"},
    pair{"storage.candidates_timeout_seconds", "0"},
    pair{"storage.check_interval_seconds", "0"},
    pair{"storage.max_candidates", "0"},
    pair{"storage.stored_grace_seconds", "-1"},
    pair{"storage.search_cache_ttl_seconds", "0"},
    pair{"storage.search_min_bits", "257"},
    pair{"storage.max_search_results", "0"},
    pair{"storage.eviction_factor_floor", "-0.1"},
    pair{"storage.eviction_size_factor_floor", "1.1"},
    pair{"storage.max_decompressed_list_bytes", "0"},
    pair{"storage.max_decompressed_bundle_bytes", "0"},
    pair{"storage.max_object_bytes", "0"},
    pair{"storage.max_object_bytes", "1048577"},
    pair{"storage.max_application_store_bytes", "0"},
    pair{"network.max_bundles_request_bytes", "0"},
    pair{"storage.max_cached_bundles", "0"},
    pair{"identity.provisional_trust_attempts", "1"},
    pair{"identity.max_tracked_signers", "0"},
    pair{"identity.signature_max_age_seconds", "0"},
    pair{"identity.signature_clock_skew_seconds", "-1"},
    pair{"stats.derive_interval_seconds", "1e10"},
    pair{"stats.max_list_bytes", "63"},
    pair{"stats.max_list_bytes", "1048577"},
    pair{"stats.seek_entry_ttl_seconds", "0"},
    pair{"stats.max_address_failures", "0"},
    pair{"stats.max_node_failures", "0"},
};

// The lines the log writes, from any thread.
struct KeptLines {
    mutex lock;
    vector<string> lines;
};

// Keeps each line it is given.
class KeepingOutput : public ILogOutput {
public:
    explicit KeepingOutput(shared_ptr<KeptLines> kept);

    void log(string_view line) override;

private:
    shared_ptr<KeptLines> m_kept;
};

KeepingOutput::KeepingOutput(shared_ptr<KeptLines> kept)
    : m_kept(std::move(kept)) {}

void KeepingOutput::log(string_view line) {
    const scoped_lock guard(m_kept->lock);

    m_kept->lines.emplace_back(line);
}

// Settings named "section.name", each with its value as YAML writes it.
using Values = map<string, string>;

// The settings that values give, laid out in sections.
SettingsFile settings_of(const Values& values) {
    map<string, string> sections;
    string text;

    for (const auto& [name, value] : values) {
        const auto dot = name.find('.');

        sections[name.substr(0, dot)] += "  " + name.substr(dot + 1) + ": " + value + "\n";
    }

    for (const auto& [section, lines] : sections) {
        text += section + ":\n";
        text += lines;
    }

    return SettingsFile::parse(text);
}

// The settings of a node keeping its data in data_dir, and listening on the
// loopback address, at a port the system picks, with /config at another.
Values loopback(const path& data_dir) {
    return {
        {"storage.data_dir", "'" + data_dir.string() + "'"},
        {"network.listen_address", "127.0.0.1"},
        {"network.listen_port", "0"},
        {"network.config_port", "0"},
    };
}

// A node made with settings and seeds, on the heap. ThreadSanitizer knows a
// lock by its address, and is not told when a std::mutex is destroyed, so it
// would take a lock of a node made on the stack for the lock another node,
// as Node::run() makes one, later has there, and find them taken in an order
// neither is. It is told when memory on the heap is freed.
unique_ptr<const Node> node_of(const SettingsFile& settings,
                               const vector<string>& seeds = {}) {
    return make_unique<const Node>(settings, seeds);
}

// What making a node with values and seeds says, when it turns them down as
// unusable, or nothing if it does not.
string refusal(const Values& values, const vector<string>& seeds = {}) {
    try {
        const auto node = node_of(settings_of(values), seeds);
    } catch (const invalid_argument& error) {
        return error.what();
    }

    return "";
}

// Writes a content archive to file, holding each of objects, a name and what
// is read under it, which need not be what the name is the hash of.
void write_archive(const path& file, const map<string, string>& objects) {
    mz_zip_archive zip{};

    ASSERT_TRUE(mz_zip_writer_init_file(&zip, file.c_str(), 0));

    for (const auto& [name, body] : objects) {
        EXPECT_TRUE(mz_zip_writer_add_mem(&zip, name.c_str(), body.data(), body.size(),
                                          MZ_NO_COMPRESSION));
    }

    EXPECT_TRUE(mz_zip_writer_finalize_archive(&zip));
    EXPECT_TRUE(mz_zip_writer_end(&zip));
}

// Writes a content archive to file, holding body under each of identifiers.
void write_archive(const path& file, const vector<Identifier>& identifiers, const string& body) {
    map<string, string> objects;

    transform(identifiers.begin(), identifiers.end(), inserter(objects, objects.end()),
              [&body](const Identifier& identifier) {
        return pair(identifier.to_string(), body);
    });
    write_archive(file, objects);
}

// The files as storage.archives lists them.
string archives_value(const vector<path>& files) {
    string listed;

    for (const auto& file : files) {
        listed += (listed.empty() ? "'" : ", '") + file.string() + "'";
    }

    return "[" + listed + "]";
}

// The body of answer, after its head.
string body_of(const string& answer) {
    const auto end_of_head = answer.find("\r\n\r\n");

    return string::npos == end_of_head ? "" : answer.substr(end_of_head + 4);
}

// Where /config is, as the main port of node says, sending a GET of /config/
// there.
Address config_address_of(const Node& node) {
    const string location_field = "\r\nLocation: http://127.0.0.1:";
    const auto moved = answer_to(node.local_address(),
                                 "GET /config/ HTTP/1.1\r\nHost: 127.0.0.1\r\n"
                                 "Connection: close\r\n\r\n");
    const auto location = moved.find(location_field);

    if (string::npos == location) {
        throw runtime_error("The main port does not say where /config is: " + moved);
    }

    const auto port_start = location + location_field.size();
    const auto port = moved.substr(port_start, moved.find('/', port_start) - port_start);

    return {"127.0.0.1", static_cast<Address::Port>(stoul(port))};
}

// The value of the header name in answer, or nothing when it has none.
string header_of(const string& answer, const string& name) {
    const auto field = "\r\n" + name + ": ";
    const auto found = answer.find(field);

    if (string::npos == found) {
        return "";
    }

    const auto start = found + field.size();

    return answer.substr(start, answer.find("\r\n", start) - start);
}

// A GET of /config/'s page, at host, giving a credential.
string config_page_request(const string& host) {
    return "GET /config/ HTTP/1.1\r\nHost: " + host
           + "\r\nAuthorization: Basic YWRtaW46c2VjcmV0\r\nConnection: close\r\n\r\n";
}

// A GET of /config/api from a page of /config at host, as a Host header names
// it, giving the credential admin:secret, on a connection the node closes
// once it answers.
string config_api_request(const string& host) {
    return "GET /config/api HTTP/1.1\r\nHost: " + host + "\r\nReferer: http://" + host
           + "/config/\r\nAuthorization: Basic YWRtaW46c2VjcmV0\r\nConnection: close\r\n\r\n";
}

// A request for the tasks of kind, "builds", "exports", or "restores", or for
// the jobs, "backups", from a page of /config at host, as config_api_request()
// makes one, that has body, or none.
string tasks_request(const string& method, const string& kind, const string& host,
                     const string& body = "") {
    return method + " /config/api/" + kind + " HTTP/1.1\r\nHost: " + host + "\r\nReferer: http://"
           + host + "/config/\r\nAuthorization: Basic YWRtaW46c2VjcmV0\r\n"
           + "Content-Type: application/json\r\nConnection: close\r\nContent-Length: "
           + to_string(body.size()) + "\r\n\r\n" + body;
}

// Asks for a task of kind, or a job, on node's /config.
void ask_for(const Node& node, const string& kind, const Json& request) {
    const auto config = config_address_of(node);
    const auto host = "127.0.0.1:" + to_string(config.port());
    const auto answer =
        answer_to(config, tasks_request("POST", kind, host, request.to_string()));

    ASSERT_EQ(answer.rfind("HTTP/1.1 202 ", 0), 0U) << answer;
}

void ask_to_build(const Node& node, const path& folder) {
    ask_for(node, "builds", Json(Json::Object{{"directory", Json(folder.string())}}));
}

void ask_to_restore(const Node& node, const string& bundle, const path& folder) {
    ask_for(node, "restores", Json(Json::Object{
                                  {"bundle", Json(bundle)},
                                  {"directory", Json(folder.string())},
                              }));
}

// The text of a bundle of a folder, each of files a name and the one part it
// has.
string folder_bundle(const map<string, Identifier>& files) {
    string contents;

    for (const auto& [name, part] : files) {
        contents += (contents.empty() ? "\"" : ", \"") + name + R"(": {"contents": [")"
                    + part.to_string() + R"("]})";
    }

    return R"({"contents": {)" + contents + "}}";
}

// The one task of kind node was asked for, as its /config reports it, once it
// is finished. Throws runtime_error if the wait for that ends.
Json finished(const Node& node, const string& kind) {
    const auto config = config_address_of(node);
    const auto host = "127.0.0.1:" + to_string(config.port());
    const auto deadline = steady_clock::now() + log_timeout;

    while (steady_clock::now() < deadline) {
        const auto answer = answer_to(config, tasks_request("GET", kind, host));

        if (0 == answer.rfind("HTTP/1.1 200 ", 0)) {
            const auto report = Json::parse(body_of(answer));
            const auto& tasks = report.find(kind)->array();

            if (!tasks.empty() && !tasks.front().find("finished_at")->is_null()) {
                return tasks.front();
            }
        }

        sleep_for(retry_interval);
    }

    throw runtime_error("The task did not finish");
}

Json finished_build(const Node& node) {
    return finished(node, "builds");
}

// More than any bundle the tests build is, decompressed.
constexpr size_t max_bundle_bytes = 100'000;

// The text of the bundle folder is built as by node, as its main port serves
// it, decompressed.
string built_bundle(const Node& node, const path& folder) {
    ask_to_build(node, folder);

    const auto build = finished_build(node);

    EXPECT_EQ(build.find("status")->string(), "done") << build.to_string();

    const auto body = body_of(
        answer_to(node.local_address(), get("/data/" + build.find("bundle")->string())));

    return Converter::text_of(Zlib::decompress(Converter::bytes_of(body), max_bundle_bytes)
                                  .value_or(Zlib::Data()));
}

void ask_to_back_up(const Node& node, const path& folder) {
    ask_for(node, "backups", Json(Json::Object{{"directory", Json(folder.string())}}));
}

// The one backup job of node, as its /config reports it, once it has a bundle
// other than previous. Throws runtime_error if the wait for that ends.
Json backed_up(const Node& node, const string& previous = "") {
    const auto config = config_address_of(node);
    const auto host = "127.0.0.1:" + to_string(config.port());
    const auto deadline = steady_clock::now() + log_timeout;

    while (steady_clock::now() < deadline) {
        const auto answer = answer_to(config, tasks_request("GET", "backups", host));

        if (0 == answer.rfind("HTTP/1.1 200 ", 0)) {
            const auto report = Json::parse(body_of(answer));
            const auto& jobs = report.find("jobs")->array();

            if (!jobs.empty() && !jobs.front().find("bundle")->is_null()
                && jobs.front().find("bundle")->string() != previous) {
                return jobs.front();
            }
        }

        sleep_for(retry_interval);
    }

    throw runtime_error("The folder was not backed up");
}

void set_attribute(const path& target, const string& name, string_view value) {
    // open() takes the mode of a file it makes as C's variable arguments.
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg)
    const auto descriptor = ::open(target.c_str(), O_RDONLY | O_CLOEXEC);

    EXPECT_NO_THROW(ExtendedAttributes::set(descriptor, name, Converter::bytes_of(value)));
    (void)::close(descriptor);
}

// A PUT of body to a value movie's store keeps, from its page at host,
// unsigned, on a connection the node closes once it answers.
string store_put(const string& host, const string& body) {
    return "PUT /data/store/movie/last HTTP/1.1\r\nHost: " + host + "\r\nReferer: http://" + host
           + "/movie/\r\nContent-Type: application/json\r\nConnection: close\r\n"
             "Content-Length: "
           + to_string(body.size()) + "\r\n\r\n" + body;
}

// A POST of body to /data/bundles, from movie's page, on a connection the node
// closes once it answers.
string bundle_post(const string& body) {
    return "POST /data/bundles HTTP/1.1\r\nHost: localhost:8080\r\n"
           "Referer: http://localhost:8080/movie/\r\nContent-Type: application/json\r\n"
           "Connection: close\r\nContent-Length: "
           + to_string(body.size()) + "\r\n\r\n" + body;
}

// The next request on connection, its line and headers and body, once one
// comes that starts with start.
string next_request(ISocket& connection, const string& start) {
    while (const auto request = read_request(connection)) {
        if (0 == request->rfind(start, 0)) {
            return *request;
        }
    }

    throw runtime_error("The node closed the connection before it sent " + start);
}

// Answers what a node sends on connection at first contact as the node peer
// is: it takes the node's key and node list, sends its own key, and has no
// list to send.
void make_first_contact(ISocket& connection, const NodeIdentity& peer) {
    using Status = ResponseCode::Status;

    const auto key_target = "/data/" + peer.id().to_string();
    const vector<pair<string, pair<Status, string>>> exchange{
        {"PUT /data/", {Status::Created, ""}},
        {"GET " + key_target, {Status::Ok, peer.public_pem()}},
        {"POST /data/nodes", {Status::Accepted, ""}},
        {"GET /data/seek", {Status::NotFound, ""}},
        {"GET /data/nodes", {Status::NotFound, ""}},
    };

    for (const auto& [asked, answered] : exchange) {
        Response response;

        (void)next_request(connection, asked);
        response.set_status_code(answered.first);
        response.headers().set("Content-Length", to_string(answered.second.size()));
        response.set_body(answered.second);
        MessageSigner(peer).sign(response);
        connection.send_all(response.to_string());
    }
}

// Runs a node with values until it is sent signal, which is sent before it
// starts, and held back from this thread until the node takes it.
void run_until(int signal, const Values& values) {
    sigset_t signals{};
    sigset_t previous{};

    (void)sigemptyset(&signals);
    (void)sigaddset(&signals, signal);
    (void)pthread_sigmask(SIG_BLOCK, &signals, &previous);
    (void)pthread_kill(pthread_self(), signal);
    EXPECT_NO_THROW(Node::run(settings_of(values)));
    (void)pthread_sigmask(SIG_SETMASK, &previous, nullptr);
}

// Each test has a directory for the node's data, and keeps what the node
// logs.
class NodeTest : public Test {
protected:
    void SetUp() override {
        Logger::remove_all_outputs();
        Logger::add_output(make_unique<KeepingOutput>(m_kept));
    }

    void TearDown() override {
        Logger::remove_all_outputs();
    }

    [[nodiscard]] const path& data_dir() const noexcept {
        return m_directory.directory();
    }

    // Whether a line the log wrote holds text.
    [[nodiscard]] bool logged(string_view text) const {
        const scoped_lock guard(m_kept->lock);

        return any_of(m_kept->lines.begin(), m_kept->lines.end(),
                      [text](const string& line) {
            return string::npos != line.find(text);
        });
    }

    // Whether a line the log wrote holds text, once one does, or the wait for
    // it ends.
    [[nodiscard]] bool logged_eventually(string_view text) const {
        const auto deadline = steady_clock::now() + log_timeout;

        while (!logged(text) && steady_clock::now() < deadline) {
            sleep_for(retry_interval);
        }

        return logged(text);
    }

    // Where cas/ keeps the content of identifier.
    [[nodiscard]] path cas_file(const Identifier& identifier) const {
        constexpr size_t prefix_digits = 3;

        return data_dir() / "cas" / identifier.algorithm()
               / identifier.hash().substr(0, prefix_digits) / identifier.hash();
    }

    // Keeps text in cas/, before a node is made, and says its id.
    [[nodiscard]] Identifier keep(string_view text) const {
        auto identifier = Identifier::of(Converter::bytes_of(text));

        write_file(cas_file(identifier), text);
        return identifier;
    }

private:
    ScratchDirectory m_directory;
    shared_ptr<KeptLines> m_kept = make_shared<KeptLines>();
};

} // namespace

TEST_F(NodeTest, LaysOutTheDataDirectory) {
    const auto node = node_of(settings_of(loopback(data_dir())));

    EXPECT_TRUE(is_directory(data_dir() / "cas"));
    EXPECT_TRUE(is_directory(data_dir() / "incoming"));
}

TEST_F(NodeTest, ListensWhereTheSettingsSay) {
    const auto node = node_of(settings_of(loopback(data_dir())));

    EXPECT_EQ(node->local_address().host(), "127.0.0.1");
    EXPECT_NE(node->local_address().port(), 0);
}

// Its settings, the address it listens on, and each setting it does not use.
TEST_F(NodeTest, LogsItsSettings) {
    auto values = loopback(data_dir());

    values["storage.max_storage_bytes"] = "5000000";
    values["storage.max_decompressed_list_bytes"] = "8388608";
    values["storage.max_decompressed_bundle_bytes"] = "33554432";
    values["karma.mining"] = "false";
    values["network.config_hosts"] = "[localhost, '*.example']";

    const auto node = node_of(settings_of(values));

    EXPECT_TRUE(logged("storage.data_dir = " + data_dir().string()));
    EXPECT_TRUE(logged("network.listen_address = 127.0.0.1"));
    EXPECT_TRUE(logged("network.listen_port = 0"));
    EXPECT_TRUE(logged("network.config_port = 0"));
    EXPECT_TRUE(logged("network.config_hosts = [localhost, *.example]"));
    EXPECT_TRUE(logged("/config is at http://127.0.0.1:"));
    EXPECT_TRUE(logged("logging.level = INFO"));
    EXPECT_TRUE(logged("storage.max_storage_bytes = 5000000"));
    EXPECT_TRUE(logged("storage.max_decompressed_list_bytes = 8388608"));
    EXPECT_TRUE(logged("storage.max_decompressed_bundle_bytes = 33554432"));
    EXPECT_TRUE(logged("Seeds: 0"));
    EXPECT_TRUE(logged("Listening on " + node->local_address().to_string()));
    EXPECT_TRUE(logged("Setting not used: karma.mining"));
}

// What it remembers of the network is kept in its database.
TEST_F(NodeTest, KeepsItsDatabase) {
    const auto node = node_of(settings_of(loopback(data_dir())));

    EXPECT_TRUE(is_regular_file(data_dir() / "libranet.sqlite3"));
}

// It holds nothing the node cannot learn again.
TEST_F(NodeTest, StartsWithANewDatabaseWhenItsOwnIsDamaged) {
    const auto database = data_dir() / "libranet.sqlite3";
    const auto damaged = data_dir() / "libranet.sqlite3.damaged";

    write_file(database, "Not a database");

    const auto node = node_of(settings_of(loopback(data_dir())));

    EXPECT_TRUE(is_regular_file(database));
    EXPECT_TRUE(is_regular_file(damaged));
    EXPECT_TRUE(logged(damaged.string()));
}

// The seeds are those the command line names, then those of the seed file.
TEST_F(NodeTest, TakesItsSeedsFromTheCommandLineAndTheSeedFile) {
    const auto seed_file = data_dir() / "seeds.json";
    auto values = loopback(data_dir());

    write_file(seed_file, R"({"nodes": {"http://127.0.0.1:9": null, "http://127.0.0.1:7": )"
                          R"("sha256/2cf24dba5fb0a30e26e83b2ac5b9e29e1b161e5c1fa7425e73043362)"
                          R"(938b9824"}})");
    values["peers.seed_file"] = "'" + seed_file.string() + "'";

    const vector<string> seeds{
        "http://127.0.0.1:8",
        "http://127.0.0.1:6=sha256/" + string(hello_hash),
    };
    const auto node = node_of(settings_of(values), seeds);

    EXPECT_TRUE(logged("Seeds: 4"));
}

// A seed that is not an http URL, or names what is not a node id, is turned
// down, before the node makes anything.
TEST_F(NodeTest, RefusesSeedsItCannotUse) {
    const auto unmade = data_dir() / "unmade";

    for (const auto* const seed : {
             "ftp://127.0.0.1:9",
             "127.0.0.1:9",
             "http://127.0.0.1:9=x",
             "http://127.0.0.1:9=sha256/abc",
         }) {
        EXPECT_NE(refusal(loopback(unmade), {seed}).find("--seed:"), string::npos) << seed;
        EXPECT_FALSE(exists(unmade)) << seed;
    }
}

// A seed file it cannot read, or that is not a node list of http endpoints
// and node ids, is turned down, before the node makes anything.
TEST_F(NodeTest, RefusesASeedFileItCannotUse) {
    const auto unmade = data_dir() / "unmade";
    const auto not_json = data_dir() / "not.json";
    const auto not_a_list = data_dir() / "not-a-list.json";
    const auto bad_id = data_dir() / "bad-id.json";

    write_file(not_json, "{");
    write_file(not_a_list, R"({"peers": {}})");
    write_file(bad_id, R"({"nodes": {"http://127.0.0.1:9": "sha256/abc"}})");

    for (const auto& file : {
             data_dir() / "missing.json",
             not_json,
             not_a_list,
             bad_id,
         }) {
        auto values = loopback(unmade);

        values["peers.seed_file"] = "'" + file.string() + "'";

        EXPECT_NE(refusal(values).find("peers.seed_file:"), string::npos) << file;
        EXPECT_FALSE(exists(unmade)) << file;
    }
}

// What cas/ holds is served from /data.
TEST_F(NodeTest, ServesWhatCasHolds) {
    write_file(data_dir() / "cas" / "sha256" / "2cf" / hello_hash, hello);

    const auto node = node_of(settings_of(loopback(data_dir())));
    const auto answer = answer_to(node->local_address(), get_hello());

    EXPECT_EQ(answer.rfind("HTTP/1.1 200 OK\r\n", 0), 0U) << answer;
    EXPECT_EQ(answer.substr(answer.find("\r\n\r\n")), "\r\n\r\nhello");
}

// Its key is made the first time it starts, and only its owner may read it.
TEST_F(NodeTest, MakesItsKeyTheFirstTimeItStarts) {
    const auto node = node_of(settings_of(loopback(data_dir())));

    EXPECT_EQ(status(data_dir() / "node-key.pem").permissions(),
              perms::owner_read | perms::owner_write);
    EXPECT_TRUE(logged("Made the node's key: " + (data_dir() / "node-key.pem").string()));
    EXPECT_TRUE(logged("Node id: sha256/"));
}

// The key it is given is its own, and its id, which it logs, names its
// public key in /data.
TEST_F(NodeTest, ServesItsPublicKeyUnderItsId) {
    write_file(data_dir() / "node-key.pem", python_private_pem);
    permissions(data_dir() / "node-key.pem",
                perms::owner_read | perms::owner_write);

    const auto node = node_of(settings_of(loopback(data_dir())));
    const auto answer = answer_to(node->local_address(),
                                  string("GET /data/sha256/") + python_hash
                                      + " HTTP/1.1\r\nConnection: close\r\n"
                                        "X-Node-Signature: test\r\n\r\n");

    EXPECT_TRUE(logged(string("Node id: sha256/") + python_hash));
    EXPECT_EQ(answer.rfind("HTTP/1.1 200 OK\r\n", 0), 0U) << answer;
    EXPECT_EQ(answer.substr(answer.find("\r\n\r\n")), string("\r\n\r\n") + python_public_pem);
}

// Each answer it sends is signed with its key, naming its id, and an
// unsigned upload is refused (HandshakeProtocol §2.1).
TEST_F(NodeTest, SignsItsAnswersAndRefusesUnsignedUploads) {
    write_file(data_dir() / "node-key.pem", python_private_pem);
    permissions(data_dir() / "node-key.pem",
                perms::owner_read | perms::owner_write);

    const auto node = node_of(settings_of(loopback(data_dir())));
    const auto answer = answer_to(node->local_address(),
                                  string("PUT /data/sha256/") + hello_hash
                                      + " HTTP/1.1\r\nConnection: close\r\n"
                                        "Content-Length: 5\r\n\r\nhello");

    EXPECT_EQ(answer.rfind("HTTP/1.1 401 Unauthorized\r\n", 0), 0U) << answer;
    EXPECT_NE(answer.find(string(";keyid=\"sha256/") + python_hash + "\""), string::npos)
        << answer;
    EXPECT_FALSE(exists(data_dir() / "cas" / "sha256" / "2cf" / hello_hash));
}

// A body larger than storage.max_object_bytes is refused unread.
TEST_F(NodeTest, RefusesBodiesLargerThanItsSetting) {
    auto values = loopback(data_dir());

    values["storage.max_object_bytes"] = "4";

    const auto node = node_of(settings_of(values));
    const auto answer = answer_to(node->local_address(),
                                  string("PUT /data/sha256/") + hello_hash
                                      + " HTTP/1.1\r\nConnection: close\r\n"
                                        "Content-Length: 5\r\n\r\nhello");

    EXPECT_EQ(answer.rfind("HTTP/1.1 413 Payload Too Large\r\n", 0), 0U) << answer;
    EXPECT_TRUE(logged("storage.max_object_bytes = 4"));
}

// A request whose line and headers are longer than network.max_header_bytes is
// refused.
TEST_F(NodeTest, RefusesHeadersLargerThanItsSetting) {
    auto values = loopback(data_dir());

    values["network.max_header_bytes"] = "64";

    const auto node = node_of(settings_of(values));
    const auto answer = answer_to(node->local_address(), get_hello());

    EXPECT_EQ(answer.rfind("HTTP/1.1 414 ", 0), 0U) << answer;
}

// A connection that sends nothing for network.idle_timeout_seconds is closed.
TEST_F(NodeTest, ClosesIdleConnectionsAsItsSettingSays) {
    constexpr auto most = seconds(30);
    auto values = loopback(data_dir());

    values["network.idle_timeout_seconds"] = "0.05";

    const auto node = node_of(settings_of(values));
    const auto connected = steady_clock::now();

    (void)answer_to(node->local_address(), "GET /data/sha256/");

    EXPECT_LT(steady_clock::now() - connected, most);
}

// A client that takes longer over its headers than
// network.header_timeout_seconds is given up on.
TEST_F(NodeTest, GivesUpOnSlowHeadersAsItsSettingSays) {
    constexpr auto most = seconds(20);
    auto values = loopback(data_dir());

    values["network.header_timeout_seconds"] = "0.05";

    const auto node = node_of(settings_of(values));
    const auto connected = steady_clock::now();

    EXPECT_EQ(answer_to(node->local_address(), "GET /data/sha256/"), "");
    EXPECT_LT(steady_clock::now() - connected, most);
}

// A client that sends its body slower than network.min_bytes_per_second, for
// longer than network.slow_grace_seconds, is given up on.
TEST_F(NodeTest, GivesUpOnSlowBodiesAsItsSettingsSay) {
    constexpr auto most = seconds(20);
    auto values = loopback(data_dir());

    values["network.min_bytes_per_second"] = "1000000";
    values["network.slow_grace_seconds"] = "0.05";

    const auto node = node_of(settings_of(values));
    const auto connected = steady_clock::now();

    EXPECT_EQ(answer_to(node->local_address(), string("PUT /data/sha256/") + hello_hash
                                                   + " HTTP/1.1\r\nContent-Length: 5\r\n\r\nh"),
              "");
    EXPECT_LT(steady_clock::now() - connected, most);
}

// One more connection from an address than network.max_connections_per_address
// is closed.
TEST_F(NodeTest, ServesAsManyConnectionsFromAnAddressAsItsSettingSays) {
    const auto host = own_address();
    auto values = loopback(data_dir());

    if (!host) {
        GTEST_SKIP() << "This machine has no address but loopback";
    }

    values["network.listen_address"] = *host;
    values["network.max_connections_per_address"] = "1";

    const auto node = node_of(settings_of(values));
    const auto first = connect_when_listening(node->local_address());
    vector<byte> start_of_answer(1);

    first->send_all("GET /data/nodes HTTP/1.1\r\n\r\n");
    ASSERT_TRUE(first->receive(start_of_answer));
    EXPECT_EQ(answer_to(node->local_address(), ""), "");
}

// One more connection than network.max_incoming_connections waits until
// another closes, where none is idle.
TEST_F(NodeTest, ServesAsManyConnectionsAtOnceAsItsSettingSays) {
    constexpr auto unanswered = milliseconds(200);
    auto values = loopback(data_dir());

    values["network.max_incoming_connections"] = "1";

    const auto node = node_of(settings_of(values));
    auto first = connect_when_listening(node->local_address());
    vector<byte> start_of_answer(1);

    // Halfway through its next request, so that it is not idle.
    first->send_all("GET /data/nodes HTTP/1.1\r\n\r\nGET /data/nodes");
    ASSERT_TRUE(first->receive(start_of_answer));

    auto second = async(launch::async, [&node] {
        return answer_to(node->local_address(), get("/data/nodes"));
    });

    EXPECT_EQ(second.wait_for(unanswered), future_status::timeout);
    first.reset();
    EXPECT_EQ(second.get().rfind("HTTP/1.1 200 OK\r\n", 0), 0U);
}

// Its node list is served in fewer bytes than stats.max_list_bytes, leaving
// out what does not fit.
TEST_F(NodeTest, ServesItsNodeListWithinItsSetting) {
    auto values = loopback(data_dir());

    values["stats.max_list_bytes"] = "64";

    const auto node = node_of(settings_of(values));
    const auto answer = answer_to(node->local_address(),
                                  "GET /data/nodes HTTP/1.1\r\nConnection: close\r\n\r\n");

    EXPECT_EQ(answer.rfind("HTTP/1.1 200 OK\r\n", 0), 0U) << answer;
    EXPECT_EQ(answer.substr(answer.find("\r\n\r\n")), "\r\n\r\n{\"nodes\":{}}");
}

// Its node list names it at localhost, the port it listens on, until it is
// given another (HttpApi §10.1), and is signed as each answer is.
TEST_F(NodeTest, ServesItsOwnEndpointAsItsNodeList) {
    write_file(data_dir() / "node-key.pem", python_private_pem);
    permissions(data_dir() / "node-key.pem",
                perms::owner_read | perms::owner_write);

    const auto node = node_of(settings_of(loopback(data_dir())));
    const auto answer = answer_to(node->local_address(),
                                  "GET /data/nodes HTTP/1.1\r\nConnection: close\r\n\r\n");
    const auto port = to_string(node->local_address().port());

    EXPECT_EQ(answer.rfind("HTTP/1.1 200 OK\r\n", 0), 0U) << answer;
    EXPECT_NE(answer.find(string(";keyid=\"sha256/") + python_hash + "\""), string::npos)
        << answer;
    EXPECT_EQ(answer.substr(answer.find("\r\n\r\n")),
              "\r\n\r\n{\"nodes\":{\"http://localhost:" + port + "\":\"sha256/" + python_hash
                  + "\"}}");
}

// The pages it answers are those of the applications it ships (HttpApi §2.5).
TEST_F(NodeTest, TellsAShippedApplicationsPageItsClientIsLocal) {
    const auto node = node_of(settings_of(loopback(data_dir())));
    const auto answer = answer_to(node->local_address(),
                                  "GET /data/client HTTP/1.1\r\nConnection: close\r\n"
                                  "Host: 127.0.0.1:8080\r\n"
                                  "Referer: http://127.0.0.1:8080/movie/\r\n\r\n");

    EXPECT_EQ(answer.rfind("HTTP/1.1 200 OK\r\n", 0), 0U) << answer;
    EXPECT_EQ(answer.substr(answer.find("\r\n\r\n")), "\r\n\r\n{\"local\":true}");
}

// The movie application, which it ships, keeps its values in the data
// directory, in a file named by the hash of its name (HttpApi §13.3).
TEST_F(NodeTest, KeepsAShippedApplicationsValues) {
    const auto node = node_of(settings_of(loopback(data_dir())));
    const auto kept = answer_to(node->local_address(), store_put("localhost:8080", "1"));
    const auto refused = answer_to(node->local_address(), store_put("node.example", "2"));

    EXPECT_EQ(kept.rfind("HTTP/1.1 201 Created\r\n", 0), 0U) << kept;
    EXPECT_EQ(refused.rfind("HTTP/1.1 403 Forbidden\r\n", 0), 0U) << refused;
    EXPECT_TRUE(exists(
        data_dir() / "store"
        / "8a6ba32c9bed6ce703f999f9af6ec23686d44e144e4da572d94c8daca4a9cbab.json"));
}

// An application keeps no more than storage.max_application_store_bytes, and
// changes it at the hosts network.config_hosts names.
TEST_F(NodeTest, KeepsApplicationsValuesAsItsSettingsSay) {
    auto values = loopback(data_dir());

    values["storage.max_application_store_bytes"] = "43";
    values["network.config_hosts"] = "['*.example']";

    const auto node = node_of(settings_of(values));
    const auto kept = answer_to(node->local_address(), store_put("node.example", "1"));
    const auto too_large = answer_to(node->local_address(), store_put("node.example", "10"));
    const auto refused = answer_to(node->local_address(), store_put("localhost:8080", "1"));

    EXPECT_EQ(kept.rfind("HTTP/1.1 201 Created\r\n", 0), 0U) << kept;
    EXPECT_EQ(too_large.rfind("HTTP/1.1 413 Payload Too Large\r\n", 0), 0U) << too_large;
    EXPECT_EQ(refused.rfind("HTTP/1.1 403 Forbidden\r\n", 0), 0U) << refused;
    EXPECT_TRUE(logged("storage.max_application_store_bytes = 43"));
}

TEST_F(NodeTest, TakesBundlesFromPagesAsItsSettingSays) {
    const string bundle = R"({"bundle":{"contents":{}}})";
    auto values = loopback(data_dir());

    values["network.max_bundles_request_bytes"] = to_string(bundle.size());

    const auto node = node_of(settings_of(values));
    const auto made = answer_to(node->local_address(), bundle_post(bundle));
    const auto refused = answer_to(node->local_address(), bundle_post(bundle + " "));

    EXPECT_EQ(made.rfind("HTTP/1.1 201 Created\r\n", 0), 0U) << made;
    EXPECT_EQ(refused.rfind("HTTP/1.1 413 Payload Too Large\r\n", 0), 0U) << refused;
}

// Registered before the node starts, or while it runs.
TEST_F(NodeTest, ServesTheApplicationsItsRegistryNames) {
    const auto registry = data_dir() / "applications.json";
    const auto movie = shipped_bundle("movie").to_string();

    write_file(registry, R"({"applications":{"wiki":")" + movie + R"("}})");

    const auto node = node_of(settings_of(loopback(data_dir())));
    const auto wiki = answer_to(node->local_address(), get("/wiki/"));
    const auto root = answer_to(node->local_address(), get("/"));

    write_file(registry, R"({"applications":{"notes":")" + movie + R"("}})");

    const auto notes = answer_to(node->local_address(), get("/notes/"));

    EXPECT_EQ(wiki.rfind("HTTP/1.1 200 OK\r\n", 0), 0U) << wiki;
    EXPECT_EQ(root.rfind("HTTP/1.1 404 Not Found\r\n", 0), 0U) << root;
    EXPECT_EQ(notes.rfind("HTTP/1.1 200 OK\r\n", 0), 0U) << notes;
}

// Any client may ask, so no answer names the file.
TEST_F(NodeTest, AnswersAnErrorWhereItNeedsARegistryItCannotRead) {
    write_file(data_dir() / "applications.json", "not a registry");

    const auto node = node_of(settings_of(loopback(data_dir())));
    const string from_page = " HTTP/1.1\r\nConnection: close\r\nHost: localhost:8080\r\n"
                             "Referer: http://localhost:8080/movie/\r\n\r\n";

    for (const auto* const target :
         {"/movie/", "/data/applications", "/data/client", "/data/store/movie"}) {
        const auto answer =
            answer_to(node->local_address(), "GET " + string(target) + from_page);

        EXPECT_EQ(answer.rfind("HTTP/1.1 500 Internal Server Error\r\n", 0), 0U) << answer;
        EXPECT_EQ(answer.find("applications.json"), string::npos) << answer;
    }

    const auto nodes = answer_to(node->local_address(), get("/data/nodes"));

    EXPECT_EQ(nodes.rfind("HTTP/1.1 200 OK\r\n", 0), 0U) << nodes;
}

// Each at its name, from its bundle, which is read at /data too (HttpApi §13).
TEST_F(NodeTest, ServesTheApplicationsItShips) {
    const auto node = node_of(settings_of(loopback(data_dir())));
    const auto& address = node->local_address();

    for (const auto& [name, target] : map<string, string>{{"/", "/"}, {"movie", "/movie/"}}) {
        const auto page = answer_to(address, get(target));
        const auto file = answer_to(address, get("/data/" + shipped_bundle(name).to_string()
                                                 + "/index.html"));

        EXPECT_EQ(page.rfind("HTTP/1.1 200 OK\r\n", 0), 0U) << page;
        EXPECT_NE(page.find("\r\nContent-Type: text/html\r\n"), string::npos) << page;
        EXPECT_NE(body_of(page).find("</html>"), string::npos) << page;
        EXPECT_EQ(body_of(page), body_of(file)) << name;
    }
}

// Whose name alone is sent to its page, and any other name is the root
// application's, which holds nothing there.
TEST_F(NodeTest, ServesTheApplicationsItShipsAtTheirNamesAlone) {
    const auto node = node_of(settings_of(loopback(data_dir())));
    const auto moved = answer_to(node->local_address(), get("/movie"));
    const auto missing = answer_to(node->local_address(), get("/nosuch/"));

    EXPECT_EQ(moved.rfind("HTTP/1.1 302 Found\r\n", 0), 0U) << moved;
    EXPECT_NE(moved.find("\r\nLocation: /movie/\r\n"), string::npos) << moved;
    EXPECT_EQ(missing.rfind("HTTP/1.1 404 Not Found\r\n", 0), 0U) << missing;
}

// So that a peer finds, and reads, what it ships.
TEST_F(NodeTest, FindsWhatItShipsAsItFindsAnyContent) {
    const auto bundle = shipped_bundle("movie");
    const auto node = node_of(settings_of(loopback(data_dir())));
    const auto found = answer_to(node->local_address(), get("/data/search/" + bundle.hash()));
    const auto read = answer_to(node->local_address(), get("/data/" + bundle.to_string()));

    EXPECT_EQ(body_of(found), R"({"results":[")" + bundle.to_string() + R"("]})");
    EXPECT_EQ(read.rfind("HTTP/1.1 200 OK\r\n", 0), 0U) << read;
    EXPECT_FALSE(exists(cas_file(bundle)));
}

// A copy a peer took is deleted from cas/ alone.
TEST_F(NodeTest, KeepsWhatItShipsWhenItLetsGoOfACopy) {
    const Shipped shipped;
    const auto& bundle = shipped.bundles().at("movie");
    const auto body = shipped.source()->get(bundle).value_or(Converter::Bytes());
    auto values = loopback(data_dir());

    ASSERT_FALSE(body.empty());
    write_file(cas_file(bundle), Converter::text_of(body));
    values["network.app_wait_seconds"] = "0";

    const auto node = node_of(settings_of(values));

    Channel::post(Evictor::HandedOff::name,
                  Evictor::HandedOff{{bundle, body.size()}, Identifier("sha256", hello_hash)});
    ASSERT_TRUE(logged_eventually("Deleted " + bundle.to_string()));

    const auto page = answer_to(node->local_address(), get("/movie/"));

    EXPECT_FALSE(exists(cas_file(bundle)));
    EXPECT_EQ(page.rfind("HTTP/1.1 200 OK\r\n", 0), 0U) << page;
}

// It ships far more than the limit here, and keeps only its public key.
TEST_F(NodeTest, CountsNothingItShipsTowardItsStorageLimit) {
    auto values = loopback(data_dir());

    values["logging.level"] = "DEBUG";
    values["storage.max_storage_bytes"] = "1000";
    values["storage.min_free_bytes"] = "0";

    const auto node = node_of(settings_of(values));

    // Storage is checked as content is stored.
    Channel::post(DataStored::name,
                  DataStored{Identifier("sha256", hello_hash), nullopt, 0});

    EXPECT_TRUE(logged_eventually("Nothing more to let go of for now"));
    EXPECT_FALSE(logged("bytes over its limits"));
}

// As after a crash, which loses what was not yet committed, or with a new
// database.
TEST_F(NodeTest, MayLetGoOfWhatItHeldBeforeItStartedButHadNotRecorded) {
    const auto kept = keep("held, but not recorded");
    Channel answers(Evictor::Candidates::name);
    auto values = loopback(data_dir());

    // So that only the test asks.
    values["storage.min_free_bytes"] = "0";

    const auto node = node_of(settings_of(values));

    Channel::post(Evictor::CandidatesRequested{1, {}});

    const auto listed =
        answers.next<Evictor::Candidates>(seconds(5)).value_or(Evictor::Candidates()).objects;

    ASSERT_EQ(listed.size(), 1U);
    EXPECT_EQ(listed.front().identifier, kept);
}

// What a file needs, and is not held, is waited for no longer than
// network.app_wait_seconds, and no more of its parts are asked for ahead of
// time than network.read_ahead_parts.
TEST_F(NodeTest, ReadsFilesOfBundlesAsItsSettingsSay) {
    constexpr auto most = seconds(5);
    constexpr size_t hash_digits = 64;
    const auto first = "sha256/" + string(hash_digits, '1');
    const auto second = "sha256/" + string(hash_digits, '2');
    const auto third = "sha256/" + string(hash_digits, '3');
    const auto bundle = keep(R"({"contents": {"film": {"contents": [")" + first + R"(", ")"
                             + second + R"(", ")" + third + R"("], "sizes": [1, 1, 1]}}})");
    auto values = loopback(data_dir());

    values["network.app_wait_seconds"] = "0";
    values["network.read_ahead_parts"] = "1";

    const auto node = node_of(settings_of(values));
    Channel not_found(DataNotFound::name);
    const auto asked = steady_clock::now();
    const auto answer =
        answer_to(node->local_address(), get("/data/" + bundle.to_string() + "/film"));
    vector<string> lacked;

    EXPECT_LT(steady_clock::now() - asked, most);
    EXPECT_EQ(answer.rfind("HTTP/1.1 503 Service Unavailable\r\n", 0), 0U) << answer;

    while (const auto part = not_found.next<DataNotFound>(milliseconds::zero())) {
        lacked.push_back(part->identifier.to_string());
    }

    EXPECT_EQ(lacked, (vector<string>{first, second}));
}

// The last bundle read is kept in memory, and the one before it is not.
TEST_F(NodeTest, KeepsAsManyBundlesInMemoryAsItsSettingSays) {
    const auto first = keep(R"({"contents": {"first": {"contents": []}}})");
    const auto second = keep(R"({"contents": {"second": {"contents": []}}})");
    auto values = loopback(data_dir());

    values["network.app_wait_seconds"] = "0";
    values["storage.max_cached_bundles"] = "1";

    const auto node = node_of(settings_of(values));

    for (const auto& bundle : {first, second}) {
        const auto answer =
            answer_to(node->local_address(), get("/data/" + bundle.to_string() + "/"));

        EXPECT_EQ(answer.rfind("HTTP/1.1 200 OK\r\n", 0), 0U) << answer;
        std::filesystem::remove(cas_file(bundle));
    }

    const auto kept = answer_to(node->local_address(), get("/data/" + second.to_string() + "/"));
    const auto let_go =
        answer_to(node->local_address(), get("/data/" + first.to_string() + "/"));

    EXPECT_EQ(kept.rfind("HTTP/1.1 200 OK\r\n", 0), 0U) << kept;
    EXPECT_EQ(let_go.rfind("HTTP/1.1 503 Service Unavailable\r\n", 0), 0U) << let_go;
}

// /config is served on a port of its own, which a GET of /config/ on the main
// port is sent to, and behind a credential, which the first request captures
// in the data directory.
TEST_F(NodeTest, ServesConfigOnAPortOfItsOwn) {
    const auto node = node_of(settings_of(loopback(data_dir())));
    const auto moved = answer_to(node->local_address(),
                                 "GET /config/ HTTP/1.1\r\nHost: 127.0.0.1\r\n"
                                 "Connection: close\r\n\r\n");
    const string location_field = "\r\nLocation: http://127.0.0.1:";
    const auto location = moved.find(location_field);

    ASSERT_EQ(moved.rfind("HTTP/1.1 302 Found\r\n", 0), 0U) << moved;
    ASSERT_NE(location, string::npos) << moved;

    const auto port_start = location + location_field.size();
    const auto port = moved.substr(port_start, moved.find('/', port_start) - port_start);
    const Address config("127.0.0.1", static_cast<Address::Port>(stoul(port)));

    EXPECT_NE(config.port(), node->local_address().port());
    EXPECT_NE(moved.find("\r\nLocation: http://127.0.0.1:" + port + "/config/\r\n"),
              string::npos)
        << moved;
    EXPECT_TRUE(logged("/config is at http://127.0.0.1:" + port + "/config/"));

    const auto answer = answer_to(config, config_api_request("127.0.0.1:" + port));

    EXPECT_EQ(answer.rfind("HTTP/1.1 200 OK\r\n", 0), 0U) << answer;
    EXPECT_TRUE(is_regular_file(data_dir() / "config-credential"));
}

// Its page is the one in the bundle the node ships, which /data reads too.
TEST_F(NodeTest, ServesTheConfigApplicationItShips) {
    const auto node = node_of(settings_of(loopback(data_dir())));
    const auto config = config_address_of(*node);
    const auto page = answer_to(config, config_page_request("127.0.0.1"));
    const auto file = answer_to(node->local_address(),
                                get("/data/" + shipped_bundle("config").to_string()
                                    + "/index.html"));

    EXPECT_EQ(page.rfind("HTTP/1.1 200 OK\r\n", 0), 0U) << page;
    EXPECT_NE(body_of(page).find("</html>"), string::npos) << page;
    EXPECT_EQ(body_of(page), body_of(file));
    EXPECT_EQ(header_of(page, "ETag").rfind("\"sha256-", 0), 0U) << page;
    EXPECT_EQ(header_of(page, "ETag"), header_of(file, "ETag"));
    EXPECT_EQ(header_of(page, "Content-Security-Policy").rfind("default-src 'self';", 0), 0U)
        << page;
}

// The application's bundle is over storage.max_decompressed_bundle_bytes
// here, which keeps nothing of /config/api from being served.
TEST_F(NodeTest, ReadsTheConfigApplicationAsItsSettingsSay) {
    auto values = loopback(data_dir());

    values["storage.max_decompressed_bundle_bytes"] = "10";

    const auto node = node_of(settings_of(values));
    const auto config = config_address_of(*node);
    const auto page = answer_to(config, config_page_request("127.0.0.1"));
    const auto api = answer_to(config, config_api_request("127.0.0.1"));

    EXPECT_EQ(page.rfind("HTTP/1.1 500 Internal Server Error\r\n", 0), 0U) << page;
    EXPECT_EQ(api.rfind("HTTP/1.1 200 OK\r\n", 0), 0U) << api;
}

// /config says what the node is: the address its main port was set to listen
// at, with the port it took, and the endpoint it advertises.
TEST_F(NodeTest, SaysWhatItIsOnConfig) {
    const auto node = node_of(settings_of(loopback(data_dir())));
    const auto config = config_address_of(*node);
    const auto host = "127.0.0.1:" + to_string(config.port());
    const auto main_port = to_string(node->local_address().port());
    const auto answer = answer_to(config, "GET /config/api/node HTTP/1.1\r\nHost: " + host
                                              + "\r\nReferer: http://" + host
                                              + "/config/\r\nAuthorization: Basic "
                                                "YWRtaW46c2VjcmV0\r\nConnection: close\r\n\r\n");

    EXPECT_EQ(answer.rfind("HTTP/1.1 200 OK\r\n", 0), 0U) << answer;
    EXPECT_NE(answer.find(R"("listen_address":"127.0.0.1")"), string::npos) << answer;
    EXPECT_NE(answer.find(R"("listen_port":)" + main_port + ","), string::npos) << answer;
    EXPECT_NE(answer.find(R"("advertised_endpoint":"http://localhost:)" + main_port + "\""),
              string::npos)
        << answer;
}

// network.config_hosts names the hosts /config is served as, and by default
// those a browser on this machine reaches it by (HttpApi §2.3.3).
TEST_F(NodeTest, ServesConfigAsTheHostsTheSettingsName) {
    auto values = loopback(data_dir() / "named");

    values["network.config_hosts"] = "['*.example']";

    const auto node = node_of(settings_of(loopback(data_dir())));
    const auto named = node_of(settings_of(values));
    const auto config = config_address_of(*node);
    const auto named_config = config_address_of(*named);

    for (const auto* const host : {"localhost", "127.0.0.1", "[::1]"}) {
        const auto answer = answer_to(config, config_api_request(string(host) + ":8180"));

        EXPECT_EQ(answer.rfind("HTTP/1.1 200 OK\r\n", 0), 0U) << host << answer;
    }

    const auto refused = answer_to(config, config_api_request("node.example:8180"));
    const auto served = answer_to(named_config, config_api_request("node.example:8180"));

    EXPECT_EQ(refused.rfind("HTTP/1.1 403 Forbidden\r\n", 0), 0U) << refused;
    EXPECT_EQ(served.rfind("HTTP/1.1 200 OK\r\n", 0), 0U) << served;
}

// network.config_port may be neither the main port nor, when it is not set,
// left with no port above the main port to take, which is turned down before
// the node makes anything.
TEST_F(NodeTest, RefusesAConfigPortItCannotUse) {
    const auto unmade = data_dir() / "unmade";
    auto same = loopback(unmade);
    auto none_left = loopback(unmade);

    same["network.listen_port"] = "8080";
    same["network.config_port"] = "8080";
    none_left["network.listen_port"] = "65500";
    none_left.erase("network.config_port");

    EXPECT_NE(refusal(same).find("network.config_port: must not be network.listen_port"),
              string::npos);
    EXPECT_NE(refusal(none_left).find("network.config_port: must be set"), string::npos);
    EXPECT_FALSE(exists(unmade));
}

// What each directory in incoming/ holds is served from /data too.
TEST_F(NodeTest, ServesWhatIncomingHolds) {
    write_file(data_dir() / "incoming" / "batch" / "sha256" / "2cf" / hello_hash, hello);

    const auto node = node_of(settings_of(loopback(data_dir())));
    const auto answer = answer_to(node->local_address(), get_hello());

    EXPECT_EQ(answer.rfind("HTTP/1.1 200 OK\r\n", 0), 0U) << answer;
    EXPECT_EQ(answer.substr(answer.find("\r\n\r\n")), "\r\n\r\nhello");
}

// It is found and read as any content is, and not copied to cas/.
TEST_F(NodeTest, ServesWhatItsArchivesHold) {
    const auto file = data_dir() / "objects.zip";
    const Identifier identifier("sha256", hello_hash);
    auto values = loopback(data_dir());

    write_archive(file, {{identifier.to_string(), hello}});
    values["storage.archives"] = archives_value({file});

    const auto node = node_of(settings_of(values));
    const auto found = answer_to(node->local_address(), get(string("/data/search/") + hello_hash));
    const auto read = answer_to(node->local_address(), get_hello());

    EXPECT_EQ(body_of(found), R"({"results":[")" + identifier.to_string() + R"("]})");
    EXPECT_EQ(read.rfind("HTTP/1.1 200 OK\r\n", 0), 0U) << read;
    EXPECT_EQ(body_of(read), hello);
    EXPECT_FALSE(exists(cas_file(identifier)));
}

TEST_F(NodeTest, NamesNoMoreThanItsSettingInASearch) {
    const auto file = data_dir() / "objects.zip";
    const Identifier nearest("sha256", hello_hash);
    const Identifier near("sha256", string(hello_hash).replace(63, 1, "0"));
    auto values = loopback(data_dir());

    write_archive(file, {{nearest.to_string(), hello}, {near.to_string(), hello}});
    values["storage.archives"] = archives_value({file});
    values["storage.max_search_results"] = "1";

    const auto node = node_of(settings_of(values));
    const auto found = answer_to(node->local_address(), get(string("/data/search/") + hello_hash));

    EXPECT_EQ(body_of(found), R"({"results":[")" + nearest.to_string() + R"("]})");
}

// Each object is held in two places, and each place says which it is.
TEST_F(NodeTest, ReadsItsArchivesInOrderBetweenWhatItKeepsAndWhatItShips) {
    const auto first = data_dir() / "first.zip";
    const auto second = data_dir() / "second.zip";
    const auto in_cas = Identifier::of(Converter::bytes_of("in cas"));
    const auto in_incoming = Identifier::of(Converter::bytes_of("in incoming"));
    const auto in_archives = Identifier::of(Converter::bytes_of("in archives"));
    const auto in_shipped = shipped_bundle("movie");
    const map<Identifier, string> read_from{
        {in_cas, "cas"},
        {in_incoming, "incoming"},
        {in_archives, "first"},
        {in_shipped, "second"},
    };
    auto values = loopback(data_dir());

    write_file(cas_file(in_cas), "cas");
    write_file(data_dir() / "incoming" / "batch"
                   / cas_file(in_incoming).lexically_relative(data_dir() / "cas"),
               "incoming");
    write_archive(first, {in_cas, in_incoming, in_archives}, "first");
    write_archive(second, {in_archives, in_shipped}, "second");
    values["storage.archives"] = archives_value({first, second});

    const auto node = node_of(settings_of(values));

    for (const auto& [identifier, place] : read_from) {
        const auto answer =
            answer_to(node->local_address(), get("/data/" + identifier.to_string()));

        EXPECT_EQ(body_of(answer), place) << identifier.to_string();
    }
}

// Each is logged as an error, with its name and why, and those after it are
// still read.
TEST_F(NodeTest, StartsWithoutAnArchiveItCannotOpen) {
    const auto missing = data_dir() / "missing.zip";
    const auto damaged = data_dir() / "damaged.zip";
    const auto whole = data_dir() / "whole.zip";
    const string refused = "Cannot open the content archive ";
    auto values = loopback(data_dir());

    write_file(damaged, "Not a zip");
    write_archive(whole, {{Identifier("sha256", hello_hash).to_string(), hello}});
    values["logging.level"] = "ERROR";
    values["storage.archives"] = archives_value({missing, damaged, whole});

    const auto node = node_of(settings_of(values));

    EXPECT_TRUE(logged(refused + missing.string() + ": file open failed"));
    EXPECT_TRUE(logged(refused + damaged.string() + ": "));
    EXPECT_FALSE(logged(refused + whole.string()));
    EXPECT_EQ(body_of(answer_to(node->local_address(), get_hello())), hello);
}

// An archive holds more than the limit here, and cas/ only its public key.
TEST_F(NodeTest, CountsNothingItsArchivesHoldTowardItsStorageLimit) {
    constexpr size_t archived_bytes = 5000;
    const auto file = data_dir() / "objects.zip";
    const string body(archived_bytes, 'a');
    const auto archived = Identifier::of(Converter::bytes_of(body));
    auto values = loopback(data_dir());

    write_archive(file, {{archived.to_string(), body}});
    values["logging.level"] = "DEBUG";
    values["storage.archives"] = archives_value({file});
    values["storage.max_storage_bytes"] = "1000";
    values["storage.min_free_bytes"] = "0";

    const auto node = node_of(settings_of(values));

    EXPECT_EQ(body_of(answer_to(node->local_address(), get("/data/" + archived.to_string()))),
              body);

    // Storage is checked as content is stored.
    Channel::post(DataStored::name,
                  DataStored{Identifier("sha256", hello_hash), nullopt, 0});

    EXPECT_TRUE(logged_eventually("Nothing more to let go of for now"));
    EXPECT_FALSE(logged("bytes over its limits"));
}

// Only what cas/ holds may be handed off and deleted.
TEST_F(NodeTest, LetsGoOfNothingItsArchivesHold) {
    const auto file = data_dir() / "objects.zip";
    const auto kept = keep("held in cas/");
    Channel answers(Evictor::Candidates::name);
    auto values = loopback(data_dir());

    write_archive(file, {{Identifier("sha256", hello_hash).to_string(), hello}});
    values["storage.archives"] = archives_value({file});
    // So that only the test asks.
    values["storage.min_free_bytes"] = "0";

    const auto node = node_of(settings_of(values));

    EXPECT_EQ(body_of(answer_to(node->local_address(), get_hello())), hello);

    Channel::post(Evictor::CandidatesRequested{1, {}});

    const auto listed =
        answers.next<Evictor::Candidates>(seconds(5)).value_or(Evictor::Candidates()).objects;

    ASSERT_EQ(listed.size(), 1U);
    EXPECT_EQ(listed.front().identifier, kept);
}

// A client that connects and sends nothing does not keep the node from
// stopping.
TEST_F(NodeTest, StopsWithinFiveSecondsWithAClientConnected) {
    constexpr auto most = seconds(5);
    auto node = make_unique<Node>(settings_of(loopback(data_dir())));
    const auto client = connect_when_listening(node->local_address());

    client->send_all("GET /data/sha256/");

    const auto stopping = steady_clock::now();

    node.reset();

    EXPECT_LT(steady_clock::now() - stopping, most);
}

// A peer that takes what the node pushes to it, and never answers, does not
// keep the node from stopping: the request timeout, 30 s, is not waited for.
TEST_F(NodeTest, StopsPromptlyWhileAPeerLeavesAPushUnanswered) {
#ifdef LIBRANET_SANITIZED
    constexpr auto most = seconds(10);
#else
    constexpr auto most = seconds(2);
#endif
    const ScratchDirectory peer_directory;
    const MemorySource peer_store;
    const NodeIdentity peer(peer_directory.directory() / "peer.pem", peer_store);
    const auto identifier = keep(hello);
    const auto listener = ISocket::bind(Address("127.0.0.1", 0));
    Channel connected(Connections::PeersConnected::name);

    listener->listen(1);

    const vector<string> seeds{"http://" + listener->local_address().to_string()};
    auto node = make_unique<Node>(settings_of(loopback(data_dir())), seeds);
    const auto connection = listener->accept();

    connection->set_receive_timeout(log_timeout);
    make_first_contact(*connection, peer);

    // None yet, and then the peer.
    ASSERT_TRUE(connected.next<Connections::PeersConnected>(log_timeout).has_value());
    ASSERT_TRUE(connected.next<Connections::PeersConnected>(log_timeout).has_value());
    Channel::post(DataStored{identifier, nullopt, string_view(hello).size()});
    (void)next_request(*connection, "PUT /data/" + identifier.to_string());

    const auto stopping = steady_clock::now();

    node.reset();

    EXPECT_LT(steady_clock::now() - stopping, most);
}

// A folder asked for on /config is built, and its content is served.
TEST_F(NodeTest, BuildsAFolder) {
    const ScratchDirectory directory;
    const auto folder = directory.directory() / "site";
    auto values = loopback(data_dir());

    write_file(folder / "greeting.txt", hello);
    values["storage.min_free_bytes"] = "0";

    const auto node = node_of(settings_of(values));
    const auto bundle = built_bundle(*node, folder);

    EXPECT_NE(bundle.find("greeting.txt"), string::npos) << bundle;
    EXPECT_NE(bundle.find(hello_hash), string::npos) << bundle;
    EXPECT_EQ(body_of(answer_to(node->local_address(), get_hello())), hello);
    EXPECT_TRUE(is_regular_file(cas_file(Identifier("sha256", hello_hash))));
}

// Even those that are symlinks to directories outside the data directory.
TEST_F(NodeTest, LeavesItsOwnDirectoriesOutOfABuild) {
    const auto folder = data_dir() / "site";
    const auto own = folder / "node-data";
    auto values = loopback(own);

    write_file(folder / "greeting.txt", hello);
    create_directories(own);

    for (const auto* const name : {"cas", "incoming"}) {
        const auto elsewhere = folder / (string("linked-") + name);

        create_directories(elsewhere);
        create_directory_symlink(elsewhere, own / name);
    }

    values["storage.min_free_bytes"] = "0";

    const auto node = node_of(settings_of(values));
    const auto bundle = built_bundle(*node, folder);

    EXPECT_NE(bundle.find("greeting.txt"), string::npos) << bundle;
    EXPECT_EQ(bundle.find("node-data"), string::npos) << bundle;
    EXPECT_EQ(bundle.find("linked-"), string::npos) << bundle;
}

TEST_F(NodeTest, LeavesExtendedAttributesOutOfABuildAsItsSettingSays) {
    const ScratchDirectory directory;
    const auto folder = directory.directory() / "site";
    const auto file = folder / "greeting.txt";
    auto values = loopback(data_dir());

    write_file(file, hello);
    set_attribute(file, "user.kept", "a");
    set_attribute(file, "user.local.mark", "b");
    values["backup.excluded_xattrs"] = "['user.local.*']";
    values["storage.min_free_bytes"] = "0";

    const auto node = node_of(settings_of(values));
    const auto bundle = built_bundle(*node, folder);

    EXPECT_NE(bundle.find("user.kept"), string::npos) << bundle;
    EXPECT_EQ(bundle.find("user.local.mark"), string::npos) << bundle;
}

// What it serves can be exported, wherever that is read from.
TEST_F(NodeTest, ExportsWhatItsArchivesHold) {
    const ScratchDirectory folder;
    const auto exported = folder.directory() / "site.zip";
    const auto text = string(R"({"contents": ["sha256/)") + hello_hash + R"("]})";
    const auto bundle = Identifier::of(Converter::bytes_of(text));
    const Identifier part("sha256", hello_hash);
    auto values = loopback(data_dir());

    write_archive(folder.directory() / "objects.zip",
                  {{bundle.to_string(), text}, {part.to_string(), hello}});
    values["storage.archives"] = archives_value({folder.directory() / "objects.zip"});

    const auto node = node_of(settings_of(values));

    ask_for(*node, "exports", Json(Json::Object{
                                  {"bundle", Json(bundle.to_string())},
                                  {"archive", Json(exported.string())},
                              }));

    const auto report = finished(*node, "exports");

    ASSERT_EQ(report.find("status")->string(), "done") << report.to_string();

    const ArchiveSource archive(exported);

    EXPECT_TRUE(archive.has(bundle));
    EXPECT_EQ(archive.get(part), Converter::bytes_of(hello));
}

// With backup.max_update_layers at 0, a folder built again is stored whole.
TEST_F(NodeTest, LayersTheVersionsOfAFolderAsItsSettingSays) {
    const ScratchDirectory directory;
    const auto folder = directory.directory() / "site";
    auto values = loopback(data_dir());

    write_file(folder / "kept.txt", "kept");
    write_file(folder / "greeting.txt", hello);
    values["storage.min_free_bytes"] = "0";
    (void)built_bundle(*node_of(settings_of(values)), folder);

    write_file(folder / "greeting.txt", "hello again");

    const auto layer = built_bundle(*node_of(settings_of(values)), folder);

    write_file(folder / "greeting.txt", "goodbye");
    values["backup.max_update_layers"] = "0";

    const auto whole = built_bundle(*node_of(settings_of(values)), folder);

    EXPECT_NE(layer.find("extensions"), string::npos) << layer;
    EXPECT_EQ(layer.find("kept.txt"), string::npos) << layer;
    EXPECT_EQ(whole.find("extensions"), string::npos) << whole;
    EXPECT_NE(whole.find("kept.txt"), string::npos) << whole;
}

// A build waits no longer than backup.storage_stall_seconds for room.
TEST_F(NodeTest, GivesUpOnABuildWhenStorageStaysFullAsItsSettingSays) {
    const ScratchDirectory folder;
    auto values = loopback(data_dir());

    write_file(folder.directory() / "greeting.txt", hello);
    values["backup.storage_stall_seconds"] = "0.01";
    values["storage.max_storage_bytes"] = "1";

    const auto node = node_of(settings_of(values));

    ask_to_build(*node, folder.directory());

    const auto build = finished_build(*node);

    EXPECT_EQ(build.find("status")->string(), "failed") << build.to_string();
    EXPECT_NE(build.to_string().find("backup.storage_stall_seconds"), string::npos)
        << build.to_string();
}

// A build that waits for room, for up to an hour, does not keep the node from
// stopping.
TEST_F(NodeTest, StopsPromptlyWhileABuildWaitsForRoom) {
#ifdef LIBRANET_SANITIZED
    constexpr auto most = seconds(10);
#else
    constexpr auto most = seconds(2);
#endif
    const ScratchDirectory folder;
    auto values = loopback(data_dir());

    write_file(folder.directory() / "greeting.txt", hello);
    values["logging.level"] = "DEBUG";
    values["storage.max_storage_bytes"] = "1";

    auto node = make_unique<Node>(settings_of(values));

    ask_to_build(*node, folder.directory());
    ASSERT_TRUE(logged_eventually("Waiting for room in storage"));

    const auto stopping = steady_clock::now();

    node.reset();

    EXPECT_LT(steady_clock::now() - stopping, most);
}

// A folder configured on /config is backed up, encrypted, and the backup is
// served. It is still a job once the node is started again.
TEST_F(NodeTest, BacksUpAFolder) {
    const ScratchDirectory folder;
    auto values = loopback(data_dir());
    string bundle;

    write_file(folder.directory() / "greeting.txt", hello);
    values["storage.min_free_bytes"] = "0";

    {
        const auto node = node_of(settings_of(values));

        ask_to_back_up(*node, folder.directory());
        bundle = backed_up(*node).find("bundle")->string();

        const auto answer = answer_to(node->local_address(), get("/data/" + bundle));

        EXPECT_EQ(answer.rfind("HTTP/1.1 200 ", 0), 0U) << answer;
        EXPECT_FALSE(exists(cas_file(Identifier("sha256", hello_hash))));
    }

    const auto job = backed_up(*node_of(settings_of(values)));

    EXPECT_EQ(job.find("directory")->string(), folder.directory().string());
    EXPECT_EQ(job.find("bundle")->string(), bundle);
}

// Without being asked again. With backup.max_update_layers at 0, each backup
// is stored whole.
TEST_F(NodeTest, KeepsAFolderBackedUpAsItsSettingsSay) {
    for (const auto& [max_layers, is_layered] : {pair{"32", true}, pair{"0", false}}) {
        const ScratchDirectory folder;
        const auto own = data_dir() / max_layers;
        auto values = loopback(own);

        write_file(folder.directory() / "kept.txt", "kept");
        write_file(folder.directory() / "greeting.txt", hello);
        values["backup.interval_seconds"] = "0.05";
        values["backup.max_update_layers"] = max_layers;
        values["storage.min_free_bytes"] = "0";

        {
            const auto node = node_of(settings_of(values));

            ask_to_back_up(*node, folder.directory());

            const auto first = backed_up(*node).find("bundle")->string();

            write_file(folder.directory() / "greeting.txt", "hello again");
            (void)backed_up(*node, first);
        }

        const auto jobs = JobsFile(own).load();

        ASSERT_EQ(jobs.size(), 1U);

        const auto& latest = jobs.begin()->second.latest;
        const auto layer_count =
            latest && latest->layering ? optional(latest->layering->layer_count) : nullopt;

        ASSERT_TRUE(layer_count.has_value());
        EXPECT_EQ(layer_count.value_or(0) > 0, is_layered) << max_layers;
    }
}

// As the node keeps the backup's entries expanded, since the bundle is
// encrypted.
TEST_F(NodeTest, LeavesExtendedAttributesOutOfABackupAsItsSettingSays) {
    const ScratchDirectory folder;
    const auto file = folder.directory() / "greeting.txt";
    auto values = loopback(data_dir());

    write_file(file, hello);
    set_attribute(file, "user.kept", "a");
    set_attribute(file, "user.local.mark", "b");
    values["backup.excluded_xattrs"] = "['user.local.*']";
    values["storage.min_free_bytes"] = "0";

    const auto node = node_of(settings_of(values));

    ask_to_back_up(*node, folder.directory());

    const auto job = backed_up(*node);
    const auto expanded =
        ExpandedBackups(data_dir(), make_shared<BackupSecret>(data_dir()))
            .load(job.find("job_id")->string(), Identifier::parse(job.find("bundle")->string()));
    const auto entries = expanded ? expanded->to_json().to_string() : "";

    EXPECT_NE(entries.find("user.kept"), string::npos) << entries;
    EXPECT_EQ(entries.find("user.local.mark"), string::npos) << entries;
}

// What a backup stores there would otherwise be a change to back up at the
// next look.
TEST_F(NodeTest, LeavesItsOwnDirectoriesOutOfABackup) {
    const auto folder = data_dir() / "site";
    auto values = loopback(folder / "node-data");

    write_file(folder / "greeting.txt", hello);
    values["backup.interval_seconds"] = "0.05";
    values["storage.min_free_bytes"] = "0";

    const auto node = node_of(settings_of(values));

    ask_to_back_up(*node, folder);

    EXPECT_TRUE(logged_eventually(folder.string() + " is unchanged since its backup"));
}

// A backup that waits for room, for up to an hour, does not keep the node from
// stopping.
TEST_F(NodeTest, StopsPromptlyWhileABackupWaitsForRoom) {
#ifdef LIBRANET_SANITIZED
    constexpr auto most = seconds(10);
#else
    constexpr auto most = seconds(2);
#endif
    const ScratchDirectory folder;
    auto values = loopback(data_dir());

    write_file(folder.directory() / "greeting.txt", hello);
    values["logging.level"] = "DEBUG";
    values["storage.max_storage_bytes"] = "1";

    auto node = make_unique<Node>(settings_of(values));

    ask_to_back_up(*node, folder.directory());
    ASSERT_TRUE(logged_eventually("Waiting for room in storage"));

    const auto stopping = steady_clock::now();

    node.reset();

    EXPECT_LT(steady_clock::now() - stopping, most);
}

// With the secret it was backed up with.
TEST_F(NodeTest, RestoresABackup) {
    const ScratchDirectory folder;
    const ScratchDirectory elsewhere;
    const auto restored = elsewhere.directory() / "restored";
    auto values = loopback(data_dir());

    write_file(folder.directory() / "greeting.txt", hello);
    values["storage.min_free_bytes"] = "0";

    const auto node = node_of(settings_of(values));

    ask_to_back_up(*node, folder.directory());
    ask_to_restore(*node, backed_up(*node).find("bundle")->string(), restored);

    const auto report = finished(*node, "restores");

    EXPECT_EQ(report.find("status")->string(), "done") << report.to_string();
    EXPECT_EQ(read_file(restored / "greeting.txt"), hello);
}

TEST_F(NodeTest, GivesUpOnARestoreAsItsSettingSays) {
    const ScratchDirectory folder;
    auto values = loopback(data_dir());

    values["backup.restore_stall_seconds"] = "0.05";

    const auto node = node_of(settings_of(values));

    ask_to_restore(*node, string("sha256/") + hello_hash, folder.directory() / "restored");

    const auto report = finished(*node, "restores");

    EXPECT_EQ(report.find("status")->string(), "failed") << report.to_string();
    EXPECT_NE(report.find("error")->string().find("Gave up"), string::npos) << report.to_string();
}

// Rather than the 10 seconds it would otherwise wait for the rest.
TEST_F(NodeTest, CarriesARestoreOnAsSoonAsItsSettingSays) {
    constexpr auto most = seconds(8);
    const ScratchDirectory folder;
    const auto restored = folder.directory() / "restored";
    const auto never = Identifier::of(Converter::bytes_of("never held"));
    const Identifier part("sha256", hello_hash);
    const auto bundle = keep(folder_bundle({{"greeting.txt", part}, {"never.txt", never}}));
    auto values = loopback(data_dir());

    values["backup.restore_resume_seconds"] = "0";

    const auto node = node_of(settings_of(values));

    ask_to_restore(*node, bundle.to_string(), restored);
    ASSERT_TRUE(logged_eventually("waits for 2 objects not held here"));

    const auto deadline = steady_clock::now() + most;

    EXPECT_EQ(keep(hello), part);
    Channel::post(DataStored{part, nullopt, string(hello).size()});

    while (!exists(restored / "greeting.txt") && steady_clock::now() < deadline) {
        sleep_for(retry_interval);
    }

    EXPECT_TRUE(exists(restored / "greeting.txt"));
}

// So that what it lacks stays in the node's seek list.
TEST_F(NodeTest, AsksForWhatARestoreLacksTwiceInTheLifeOfASeekEntry) {
    const ScratchDirectory folder;
    const Identifier lacked("sha256", hello_hash);
    Channel not_found(DataNotFound::name);
    auto values = loopback(data_dir());

    values["stats.seek_entry_ttl_seconds"] = "0.4";

    const auto node = node_of(settings_of(values));

    ask_to_restore(*node, lacked.to_string(), folder.directory() / "restored");

    const auto first = not_found.next<DataNotFound>(log_timeout);
    const auto asked_at = steady_clock::now();
    const auto second = not_found.next<DataNotFound>(log_timeout);

    if (!first || !second) {
        FAIL() << "It was not asked for twice";
    }

    EXPECT_EQ(first->identifier, lacked);
    EXPECT_EQ(second->identifier, lacked);
    EXPECT_GT(steady_clock::now() - asked_at, milliseconds(100));
}

TEST_F(NodeTest, RunStopsOnSigint) {
    run_until(SIGINT, loopback(data_dir()));

    EXPECT_TRUE(is_directory(data_dir() / "cas"));
    EXPECT_TRUE(logged("Stopping on SIGINT"));
}

TEST_F(NodeTest, RunStopsOnSigterm) {
    run_until(SIGTERM, loopback(data_dir()));

    EXPECT_TRUE(logged("Stopping on SIGTERM"));
}

TEST_F(NodeTest, LogLevels) {
    for (const auto* const level : {"CRITICAL", "ERROR", "WARNING", "INFO", "DEBUG"}) {
        auto values = loopback(data_dir());

        values["logging.level"] = level;

        EXPECT_EQ(refusal(values), "") << level;
    }
}

// The files named are shown in more detail than the rest, but for one left
// out.
TEST_F(NodeTest, LogsTheFilesItsSettingsNameInMoreDetail) {
    auto values = loopback(data_dir());

    values["logging.level"] = "WARNING";
    values["logging.info_files"] = "[web/]";
    values["logging.debug_files"] = "[peer/, '-peer/Seeker']";

    const auto node = node_of(settings_of(values));

    EXPECT_TRUE(Logger::is_shown(Logger::Level::Info, "web/Server.cpp"));
    EXPECT_FALSE(Logger::is_shown(Logger::Level::Debug, "web/Server.cpp"));
    EXPECT_TRUE(Logger::is_shown(Logger::Level::Debug, "peer/Fetch.cpp"));
    EXPECT_FALSE(Logger::is_shown(Logger::Level::Info, "peer/Seeker.cpp"));
    EXPECT_TRUE(Logger::is_shown(Logger::Level::Warning, "node/Node.cpp"));
    EXPECT_FALSE(Logger::is_shown(Logger::Level::Info, "node/Node.cpp"));
}

// Naming files never hides what the level shows of the others, and naming
// none shows nothing more.
TEST_F(NodeTest, FilesNamedForTheLogNeverHideOthers) {
    auto values = loopback(data_dir());

    values["logging.info_files"] = "[web/]";
    values["logging.debug_files"] = "[]";

    const auto node = node_of(settings_of(values));

    EXPECT_TRUE(Logger::is_shown(Logger::Level::Info, "node/Node.cpp"));
    EXPECT_FALSE(Logger::is_shown(Logger::Level::Debug, "node/Node.cpp"));
}

// Each setting it cannot use is turned down, by name, before the node makes
// anything.
TEST_F(NodeTest, RefusesSettingsItCannotUse) {
    const auto unmade = data_dir() / "unmade";

    for (const auto& [name, value] : unusable_settings) {
        auto values = loopback(unmade);

        values[name] = value;

        EXPECT_NE(refusal(values).find(string(name) + ":"), string::npos) << name << ": " << value;
        EXPECT_FALSE(exists(unmade)) << name << ": " << value;
    }
}

// 0, for a port the system picks, is one it takes, and it says so of one it
// does not.
TEST_F(NodeTest, SaysWhichPortsItMayListenOn) {
    auto values = loopback(data_dir());

    values["network.listen_port"] = "65536";

    EXPECT_EQ(refusal(values),
              "network.listen_port: must be a whole number from 0 to 65535, not '65536'");
}

// Without storage.data_dir, the node keeps its data where the Python node
// does.
TEST_F(NodeTest, DefaultDataDirectory) {
    const ScopedVariable home("HOME", data_dir().string());
    const ScopedVariable data_home("XDG_DATA_HOME", nullopt);
    auto values = loopback(data_dir());

    values.erase("storage.data_dir");

    const auto node = node_of(settings_of(values));

#if __APPLE__
    EXPECT_TRUE(is_directory(data_dir() / "Library" / "Application Support"
                             / "libranet" / "cas"));
#else
    EXPECT_TRUE(is_directory(data_dir() / ".local" / "share" / "libranet"
                             / "cas"));
#endif
}

#if !__APPLE__
TEST_F(NodeTest, DefaultDataDirectoryInXdgDataHome) {
    const ScopedVariable data_home("XDG_DATA_HOME", (data_dir() / "data").string());
    auto values = loopback(data_dir());

    values.erase("storage.data_dir");

    const auto node = node_of(settings_of(values));

    EXPECT_TRUE(is_directory(data_dir() / "data" / "libranet" / "cas"));
}
#endif

TEST_F(NodeTest, NoDefaultDataDirectoryWithoutHome) {
    const ScopedVariable home("HOME", nullopt);
    const ScopedVariable data_home("XDG_DATA_HOME", nullopt);
    auto values = loopback(data_dir());

    values.erase("storage.data_dir");

    EXPECT_NE(refusal(values).find("storage.data_dir:"), string::npos);
}

// A port another node listens on cannot be listened on. Linux lets two
// sockets bind one port, as SO_REUSEADDR asks, until one listens.
TEST_F(NodeTest, PortInUse) {
    const Node first(settings_of(loopback(data_dir())));
    auto values = loopback(data_dir());

    (void)connect_when_listening(first.local_address());
    values["network.listen_port"] = to_string(first.local_address().port());

    EXPECT_THROW(const Node second(settings_of(values)), system_error);
}
