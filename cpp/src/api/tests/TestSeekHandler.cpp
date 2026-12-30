#include <gtest/gtest.h>
#include <cstddef>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "api/SeekHandler.hpp"
#include "api/tests/Fixtures.hpp"
#include "http/Request.hpp"
#include "http/Response.hpp"
#include "logger/ILogOutput.hpp"
#include "logger/Logger.hpp"
#include "protocol/SeekList.hpp"
#include "storage/HashPrefix.hpp"
#include "storage/Identifier.hpp"
#include "storage/Zlib.hpp"
#include "types/Constants.hpp"
#include "types/Converter.hpp"
#include "web/ConnectionInfo.hpp"

using api::SeekHandler;
using fixtures::answer;
using fixtures::problem_type;
using fixtures::request_of;
using fixtures::status_of;
using fixtures::unsigned_connection;
using fixtures::with_signature;
using http::Request;
using logger::ILogOutput;
using logger::Logger;
using protocol::SeekList;
using std::cerr;
using std::make_shared;
using std::make_unique;
using std::shared_ptr;
using std::size_t;
using std::string;
using std::string_view;
using std::thread;
using std::vector;
using storage::HashPrefix;
using storage::Identifier;
using storage::Zlib;
using testing::ExitedWithCode;
using types::Converter;
using types::max_decompressed_list_size;
using web::ConnectionInfo;

namespace {

// The SHA-256 digest of "hello", as `shasum -a 256` gives it.
constexpr string_view hello_hash =
    "2cf24dba5fb0a30e26e83b2ac5b9e29e1b161e5c1fa7425e73043362938b9824";

// The id of a node, the identifier of its public key (HttpApi §11.2): here
// the SHA-256 of "abc" (FIPS 180-2 B.1).
constexpr string_view node_hash =
    "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";

// A list that seeks hello, by identifier and by the prefix of its hash, as
// it is posted.
constexpr string_view hello_list_text =
    R"({"data": ["sha256/2cf24dba5fb0a30e26e83b2ac5b9e29e1b161e5c1fa7425e73043362938b9824"],)"
    R"( "search": ["2cf2"]})";

// A list that seeks hello, by identifier and by the prefix of its hash.
SeekList hello_list() {
    return {{Identifier("sha256", string(hello_hash))}, {HashPrefix::parse("2cf2")}};
}

Request get(string uri = "/data/seek") {
    return request_of("GET", std::move(uri));
}

Request post(string body) {
    return with_signature(request_of("POST", "/data/seek", std::move(body)));
}

// A connection that carries the signature of the node node_hash names.
ConnectionInfo signed_connection() {
    auto connection = unsigned_connection();

    connection.set_node(Identifier("sha256", string(node_hash)));
    return connection;
}

// The body handler answers a GET of /data/seek with.
string served(const SeekHandler& handler) {
    return string(answer(handler, get()).body());
}

// Keeps each line it is given, where a test can read them while the Logger
// owns it.
class KeepingOutput : public ILogOutput {
public:
    explicit KeepingOutput(shared_ptr<vector<string>> lines)
        : m_lines(std::move(lines)) {
    }

    void log(string_view line) override {
        m_lines->emplace_back(line);
    }

private:
    shared_ptr<vector<string>> m_lines;
};

// Posts hello's list on a signed connection, writes what was logged at Info
// and above to stderr, and ends the program, with as many lines as were
// logged as its status.
[[noreturn]] void post_and_exit() {
    const SeekHandler handler;
    const auto lines = make_shared<vector<string>>();

    Logger::remove_all_outputs();
    Logger::add_output(make_unique<KeepingOutput>(lines));
    Logger::reset_levels(Logger::Level::Info);
    (void)answer(handler, post(string(hello_list_text)), signed_connection());
    Logger::remove_all_outputs();

    for (const auto& line : *lines) {
        cerr << line << '\n';
    }

    std::_Exit(static_cast<int>(lines->size()));
}

} // namespace

// Until the node has derived its seek list, it seeks nothing.
TEST(SeekHandlerTest, EmptyListIsServedUntilOneIsSet) {
    const SeekHandler handler;

    const auto response = answer(handler, get());

    EXPECT_EQ(response.status_code(), 200);
    EXPECT_EQ(response.headers().get("Content-Type"), "application/json");
    EXPECT_EQ(response.body(), R"({"data":[],"search":[]})");
}

TEST(SeekHandlerTest, ListSetIsServed) {
    SeekHandler handler;

    handler.set_list(hello_list());

    EXPECT_EQ(served(handler), R"({"data":["sha256/2cf24dba5fb0a30e26e83b2ac5b9e29e1b161e5c1fa)"
                               R"(7425e73043362938b9824"],"search":["2cf2"]})");
    handler.set_list(SeekList());
    EXPECT_EQ(served(handler), R"({"data":[],"search":[]})");
}

// The list served is sent in fewer bytes than the handler is told.
TEST(SeekHandlerTest, ListSetIsServedWithinTheBytesItIsGiven) {
    constexpr size_t max_served_bytes = 32;
    SeekHandler cramped(max_decompressed_list_size, max_served_bytes);
    SeekHandler roomy;

    cramped.set_list(hello_list());
    roomy.set_list(hello_list());

    EXPECT_LT(served(cramped).size(), max_served_bytes);
    EXPECT_GE(served(roomy).size(), max_served_bytes);
}

// A query does not change what the path names.
TEST(SeekHandlerTest, QueryIsTaken) {
    const SeekHandler handler;

    EXPECT_EQ(status_of(handler, get("/data/seek?from=test")), 200);
}

// A list a peer posts is taken, and not served as the node's own.
TEST(SeekHandlerTest, PostedListIsAccepted) {
    const SeekHandler handler;

    const auto from_node = answer(handler, post(string(hello_list_text)), signed_connection());
    const auto from_unknown = answer(handler, post(string(hello_list_text)));

    EXPECT_EQ(from_node.status_code(), 202);
    EXPECT_TRUE(from_node.body().empty());
    EXPECT_EQ(from_unknown.status_code(), 202);
    EXPECT_EQ(served(handler), R"({"data":[],"search":[]})");
}

// A list may be sent zlib-compressed (HttpApi §10.7.1).
TEST(SeekHandlerTest, CompressedPostedListIsAccepted) {
    const SeekHandler handler;
    const auto compressed =
        Converter::text_of(Zlib::compress(Converter::bytes_of(hello_list_text), Zlib::max_level));

    EXPECT_EQ(status_of(handler, post(compressed)), 202);
}

TEST(SeekHandlerDeathTest, PostedListIsLogged) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");

    EXPECT_EXIT(post_and_exit(), ExitedWithCode(1),
                "sha256/" + string(node_hash) + " seeks 1 identifiers and 1 prefixes");
}

// What is not a seek list is refused as one (HttpApi §10.5).
TEST(SeekHandlerTest, PostThatIsNotAListIsBadRequest) {
    const SeekHandler handler;

    const auto response = answer(handler, post("not a list"));

    EXPECT_EQ(response.status_code(), 400);
    EXPECT_EQ(response.headers().get("Content-Type"), "application/problem+json");
    EXPECT_EQ(problem_type(response), "https://libranet.org/problems/invalid-list");
    EXPECT_EQ(status_of(handler, post("")), 400);
    EXPECT_EQ(status_of(handler, post("[]")), 400);
    EXPECT_EQ(status_of(handler, post(R"({"data": "sha256/2cf2"})")), 400);
}

// A compressed list that holds more than the handler takes once
// decompressed is refused, as the protocol sets no limit of its own. One
// sent as it is is held to none.
TEST(SeekHandlerTest, ListTooLargeOnceDecompressedIsBadRequest) {
    constexpr size_t max_decompressed_list_bytes = 16;
    const SeekHandler handler(max_decompressed_list_bytes);
    const auto compressed =
        Converter::text_of(Zlib::compress(Converter::bytes_of(hello_list_text), Zlib::max_level));

    const auto response = answer(handler, post(compressed));

    EXPECT_EQ(response.status_code(), 400);
    EXPECT_EQ(problem_type(response), "https://libranet.org/problems/invalid-list");
    EXPECT_EQ(status_of(handler, post(string(hello_list_text))), 202);
}

// A method /data/seek does not take is 405, naming those it does
// (HttpApi §4).
TEST(SeekHandlerTest, OtherMethodsAreNotAllowed) {
    const SeekHandler handler;

    const auto response = answer(handler, request_of("PUT", "/data/seek", "{}"));

    EXPECT_EQ(response.status_code(), 405);
    EXPECT_EQ(response.headers().get("Allow"), "GET, POST");
    EXPECT_EQ(status_of(handler, request_of("DELETE", "/data/seek")), 405);
}

TEST(SeekHandlerTest, OtherPathsAreNotFound) {
    const SeekHandler handler;

    const auto response = answer(handler, get("/data/seek/2cf2"));

    EXPECT_EQ(response.status_code(), 404);
    EXPECT_EQ(response.headers().get("Content-Type"), "application/problem+json");
    EXPECT_EQ(status_of(handler, get("/data/seeks")), 404);
    EXPECT_EQ(status_of(handler, get("/data")), 404);
}

// A list set while GETs are answered is served whole, or the one before it.
TEST(SeekHandlerTest, ListIsSetWhileServed) {
    constexpr auto rounds = 100;
    SeekHandler handler;
    const auto empty = served(handler);
    const auto hello = hello_list().body().text;
    thread setter([&] {
        for (auto round = 0; round < rounds; ++round) {
            handler.set_list(hello_list());
        }
    });

    for (auto round = 0; round < rounds; ++round) {
        const auto body = served(handler);

        EXPECT_TRUE(empty == body || hello == body);
    }

    setter.join();
}
