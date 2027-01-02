#include <gtest/gtest.h>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <system_error>

#include "http/Request.hpp"
#include "http/tests/Fixtures.hpp"
#include "io/IReader.hpp"
#include "io/MeteredReader.hpp"

using fixtures::connection_of;
using http::Request;
using io::IReader;
using io::MeteredReader;
using std::byte;
using std::errc;
using std::make_error_code;
using std::make_unique;
using std::nullopt;
using std::optional;
using std::size_t;
using std::string;
using std::system_error;
using std::to_string;

namespace {

using Reason = Request::Refused::Reason;

// A reader of a connection that sends nothing before its timeout.
class FailingReader final : public IReader {
public:
    [[nodiscard]] optional<size_t> read_some(byte* /*data*/,
                                             size_t /*size*/) override {
        throw system_error(make_error_code(errc::timed_out), "receive");
    }
};

// How Request::read() refuses text, or nothing if it does not.
optional<Request::Refused> refusal_of(const string& text,
                                      const Request::Limits& limits = {}) {
    auto reader = connection_of(text);

    try {
        (void)Request::read(reader, limits);
    } catch (const Request::Refused& refused) {
        return refused;
    }

    return nullopt;
}

} // namespace

TEST(RequestTest, ConstructorsAndAccessors) {
    // Default constructor state
    Request request;
    EXPECT_TRUE(request.method().empty());
    EXPECT_TRUE(request.uri().empty());
    EXPECT_EQ(request.version(), "HTTP/1.1"); // Default version
    EXPECT_TRUE(request.body().empty());
    EXPECT_TRUE(request.headers().empty());

    // Setters and getters
    request.set_method("POST");
    request.set_uri("/api/v1/submit");
    request.set_version("HTTP/1.0");
    request.set_body("Hello, Server!");

    EXPECT_EQ(request.method(), "POST");
    EXPECT_EQ(request.uri(), "/api/v1/submit");
    EXPECT_EQ(request.version(), "HTTP/1.0");
    EXPECT_EQ(request.body(), "Hello, Server!");

    // Modifying headers through composition
    request.headers().set("Content-Type", "text/plain");
    EXPECT_EQ(request.headers().get("content-type"), "text/plain");
}

TEST(RequestTest, MakeSetsTheMethodTargetBodyAndType) {
    const auto request = Request::make("POST", "/data/nodes", "{}", "application/json");

    EXPECT_EQ(request.method(), "POST");
    EXPECT_EQ(request.uri(), "/data/nodes");
    EXPECT_EQ(request.version(), "HTTP/1.1");
    EXPECT_EQ(request.headers().get("Content-Type"), "application/json");
    EXPECT_EQ(request.body(), "{}");
}

TEST(RequestTest, MakeWithNoBodyOrTypeSetsNoHeaders) {
    const auto request = Request::make("GET", "/data/seek");

    EXPECT_EQ(request.method(), "GET");
    EXPECT_EQ(request.uri(), "/data/seek");
    EXPECT_TRUE(request.headers().empty());
    EXPECT_TRUE(request.body().empty());
}

TEST(RequestTest, RequestLineIsTheMethodAndTarget) {
    EXPECT_EQ(Request::make("GET", "/data/search/2c?x=1").request_line(),
              "GET /data/search/2c?x=1");
}

TEST(RequestTest, PathLeavesOutTheQuery) {
    Request request;

    EXPECT_EQ(request.path(), "");

    request.set_uri("/data/seek");
    EXPECT_EQ(request.path(), "/data/seek");

    request.set_uri("/data/seek?a=1?b=2");
    EXPECT_EQ(request.path(), "/data/seek");

    request.set_uri("/config%2Fapi?");
    EXPECT_EQ(request.path(), "/config%2Fapi");
}

TEST(RequestTest, PathAfterIsWhatFollowsThePrefix) {
    Request request;

    request.set_uri("/data/seek/x?a=/data/");
    EXPECT_EQ(request.path_after("/data/"), "seek/x");
    EXPECT_EQ(request.path_after("/data/seek/x"), "");
    EXPECT_EQ(request.path_after("/data/seek/xy"), nullopt);
    EXPECT_EQ(request.path_after("data/"), nullopt);
}

TEST(RequestTest, ParseRequestLine) {
    Request request;

    // Valid request line
    const bool success = request.try_parse_request_line("GET /index.html HTTP/1.1\r\n");
    EXPECT_TRUE(success);
    EXPECT_EQ(request.method(), "GET");
    EXPECT_EQ(request.uri(), "/index.html");
    EXPECT_EQ(request.version(), "HTTP/1.1");

    // Valid request line with extra spacing
    const bool success_spaced = request.try_parse_request_line("   POST   /submit   HTTP/1.1   ");
    EXPECT_TRUE(success_spaced);
    EXPECT_EQ(request.method(), "POST");
    EXPECT_EQ(request.uri(), "/submit");
    EXPECT_EQ(request.version(), "HTTP/1.1");

    // Malformed: missing version
    EXPECT_FALSE(request.try_parse_request_line("GET /index.html"));

    // Malformed: missing URI and version
    EXPECT_FALSE(request.try_parse_request_line("GET"));

    // Malformed: empty line
    EXPECT_FALSE(request.try_parse_request_line(""));
}

TEST(RequestTest, Serialization) {
    Request request;
    request.set_method("GET");
    request.set_uri("/test");
    request.set_version("HTTP/1.1");
    request.headers().set("Host", "localhost");

    const string serialized = request.to_string();

    // Request line + headers + blank line + body (empty)
    const string expected =
        "GET /test HTTP/1.1\r\n"
        "Host: localhost\r\n"
        "\r\n";

    EXPECT_EQ(serialized, expected);
}

TEST(RequestTest, HeadersOfAConstRequest) {
    Request request;
    request.headers().set("Host", "localhost");

    const Request& const_request = request;

    EXPECT_EQ(const_request.headers().get("host"), "localhost");
}

// The tests read optionals after ASSERT_TRUE(x.has_value()), which this
// check does not follow.
// NOLINTBEGIN(bugprone-unchecked-optional-access)

// Requests sent one after another, without waiting, are read one at a time,
// each with the body its length gives, or none without one, and once the
// connection ends, nothing more is.
TEST(RequestTest, ReadTakesOneRequestAtATime) {
    auto reader = connection_of(
        "POST /api/data HTTP/1.1\r\n"
        "Host: api.example.com\r\n"
        "Content-Length: 15\r\n"
        "\r\n"
        "{\"key\":\"value\"}"
        "GET /next HTTP/1.0\n"
        "\n");
    const Request::Limits limits{};

    const auto first = Request::read(reader, limits);
    const auto second = Request::read(reader, limits);

    ASSERT_TRUE(first.has_value());
    EXPECT_EQ(first->method(), "POST");
    EXPECT_EQ(first->uri(), "/api/data");
    EXPECT_EQ(first->version(), "HTTP/1.1");
    EXPECT_EQ(first->headers().get("host"), "api.example.com");
    EXPECT_EQ(first->headers().get("content-length"), "15");
    EXPECT_EQ(first->body(), "{\"key\":\"value\"}");
    ASSERT_TRUE(second.has_value());
    EXPECT_EQ(second->method(), "GET");
    EXPECT_EQ(second->uri(), "/next");
    EXPECT_EQ(second->version(), "HTTP/1.0");
    EXPECT_TRUE(second->headers().empty());
    EXPECT_EQ(second->body(), "");
    EXPECT_FALSE(Request::read(reader, limits).has_value());
}

// Whoever times the body apart from the head is told when it starts.
TEST(RequestTest, ReadCallsOnHeadBeforeTheBody) {
    auto reader = connection_of("POST /x HTTP/1.1\r\nContent-Length: 4\r\n\r\nbody");
    size_t calls = 0;
    size_t head_bytes = 0;

    const auto request = Request::read(reader, Request::Limits{}, [&](const Request& /*head*/) {
        ++calls;
        head_bytes = reader.bytes_read();
        return Request::Limits{}.max_body_bytes;
    });

    ASSERT_TRUE(request.has_value());
    EXPECT_EQ(calls, 1U);
    EXPECT_EQ(head_bytes, string("POST /x HTTP/1.1\r\nContent-Length: 4\r\n\r\n").size());
}

// What a request asks for may decide how large a body it may have.
TEST(RequestTest, ReadTakesALargerBodyWhereOnHeadAllowsIt) {
    const string body = "hello";
    auto reader = connection_of("POST /x HTTP/1.1\r\nContent-Length: 5\r\n\r\n" + body);
    string uri;

    const auto request = Request::read(reader, {Request::Limits{}.max_head_bytes, body.size() - 1},
                                       [&](const Request& head) {
        uri = head.uri();
        return body.size();
    });

    ASSERT_TRUE(request.has_value());
    EXPECT_EQ(request->body(), body);
    EXPECT_EQ(uri, "/x");
}

TEST(RequestTest, ReadRefusesASmallerBodyWhereOnHeadDoes) {
    const string body = "hello";
    auto reader = connection_of("POST /x HTTP/1.1\r\nContent-Length: 5\r\n\r\n" + body);
    const auto smaller = [&body](const Request& /*head*/) {
        return body.size() - 1;
    };

    EXPECT_THROW((void)Request::read(reader, Request::Limits{}, smaller), Request::Refused);
}

TEST(RequestTest, ReadOfABodyLongerThanOnePiece) {
    constexpr size_t max_body_bytes = 100'000;
    const string body(max_body_bytes, 'x');
    auto reader = connection_of("POST /upload HTTP/1.1\r\nContent-Length: "
                                + to_string(max_body_bytes) + "\r\n\r\n" + body);

    const auto request = Request::read(reader, Request::Limits{});

    ASSERT_TRUE(request.has_value());
    EXPECT_EQ(request->body(), body);
}

// A length far past what arrives leaves nothing read, without first taking
// that much memory.
TEST(RequestTest, ReadOfALengthFarPastTheBodyIsNothing) {
    constexpr size_t max_body_bytes = 99'999'999'999;
    auto reader = connection_of("POST / HTTP/1.1\r\nContent-Length: 99999999999\r\n\r\npartial");

    EXPECT_FALSE(
        Request::read(reader, Request::Limits{Request::Limits{}.max_head_bytes, max_body_bytes})
            .has_value());
}

// A connection that ends before the request is all sent leaves nothing read.
TEST(RequestTest, ReadOfARequestCutShortIsNothing) {
    for (const auto* const text : {
             "",
             "GET / HTTP/1.1",
             "GET / HTTP/1.1\r\nHost: localhost\r\n",
             "POST / HTTP/1.1\r\nContent-Length: 5\r\n\r\nhel",
         }) {
        auto reader = connection_of(text);

        EXPECT_FALSE(Request::read(reader, Request::Limits{}).has_value()) << text;
    }
}

// A request whose line cannot be read names no method or target.
TEST(RequestTest, ReadOfABadRequestLineIsRefused) {
    for (const auto* const text : {
             "\r\n\r\n",
             "GET\r\n\r\n",
             "GET /\r\n\r\n",
             "GET /\ra HTTP/1.1\r\n\r\n",
         }) {
        const auto refused = refusal_of(text);

        ASSERT_TRUE(refused.has_value()) << text;
        EXPECT_EQ(refused->reason(), Reason::Unreadable) << text;
        EXPECT_EQ(refused->request().method(), "") << text;
        EXPECT_EQ(refused->request().uri(), "") << text;
    }
}

// A line that cannot be read may hold a bundle's key, so what says it was
// refused, which may be logged, leaves it out.
TEST(RequestTest, RefusalOfARequestLineLeavesItOut) {
    const auto refused = refusal_of("GET /secret\r\n\r\n");

    ASSERT_TRUE(refused.has_value());
    EXPECT_EQ(string(refused->what()).find("secret"), string::npos);
}

// A request refused once its line is read still says what it asked for.
TEST(RequestTest, ReadOfBadHeadersIsRefused) {
    for (const auto* const headers : {
             "no colon here",
             " continues nothing",
             "Host: local\rhost",
             "Content-Length: five",
             "Content-Length: 5abc",
             "Content-Length: +5",
             "Content-Length: -5",
             "Content-Length:",
         }) {
        const auto refused = refusal_of(string("PUT /x HTTP/1.1\r\n") + headers
                                        + "\r\n\r\nhello");

        ASSERT_TRUE(refused.has_value()) << headers;
        EXPECT_EQ(refused->reason(), Reason::Unreadable) << headers;
        EXPECT_EQ(refused->request().method(), "PUT") << headers;
        EXPECT_EQ(refused->request().uri(), "/x") << headers;
    }
}

TEST(RequestTest, ReadOfATransferEncodingIsRefused) {
    const auto refused = refusal_of(
        "POST /x HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n5\r\nhello\r\n0\r\n\r\n");

    ASSERT_TRUE(refused.has_value());
    EXPECT_EQ(refused->reason(), Reason::TransferEncoded);
    EXPECT_EQ(refused->request().uri(), "/x");
}

// The request line and headers may take as many bytes as the limit allows,
// line ends included, and no more.
TEST(RequestTest, ReadOfAHeadLongerThanTheLimitIsRefused) {
    const string line = "GET /x HTTP/1.1\r\n";
    const string head = line + "Content-Length: 0\r\n\r\n";

    EXPECT_FALSE(refusal_of(head, {head.size(), 0}).has_value());

    const auto headers_refused = refusal_of(head, {head.size() - 1, 0});
    const auto line_refused = refusal_of(head, {line.size() - 1, 0});

    ASSERT_TRUE(headers_refused.has_value());
    EXPECT_EQ(headers_refused->reason(), Reason::HeadersTooLong);
    EXPECT_EQ(headers_refused->request().uri(), "/x");
    ASSERT_TRUE(line_refused.has_value());
    EXPECT_EQ(line_refused->reason(), Reason::LineTooLong);
    EXPECT_EQ(line_refused->request().uri(), "");
}

// A body larger than the limit is refused, as is one whose length is too
// large to hold.
TEST(RequestTest, ReadOfABodyLargerThanTheLimitIsRefused) {
    const string head = "PUT /x HTTP/1.1\r\nContent-Length: ";

    EXPECT_FALSE(
        refusal_of(head + "5\r\n\r\nhello", {Request::Limits{}.max_head_bytes, 5}).has_value());

    for (const auto* const length : {"6", "99999999999999999999999"}) {
        const auto refused = refusal_of(head + length + "\r\n\r\nhello!",
                                        {Request::Limits{}.max_head_bytes, 5});

        ASSERT_TRUE(refused.has_value()) << length;
        EXPECT_EQ(refused->reason(), Reason::BodyTooLarge) << length;
        EXPECT_EQ(refused->request().uri(), "/x") << length;
    }
}

// What fails the connection, as a timeout does, is not the request's fault,
// and is not a refusal.
TEST(RequestTest, ReadPassesOnWhatFailsTheConnection) {
    MeteredReader reader(make_unique<FailingReader>(), 0);

    EXPECT_THROW((void)Request::read(reader, Request::Limits{}), system_error);
}

TEST(RequestTest, IsAtOrBeneathAPathOnceDecoded) {
    EXPECT_TRUE(Request::make("GET", "/config/api").is_at_or_beneath("/config/api"));
    EXPECT_TRUE(Request::make("GET", "/config/%61pi/x?a=b").is_at_or_beneath("/config/api"));
    EXPECT_FALSE(Request::make("GET", "/config/apis").is_at_or_beneath("/config/api"));
    EXPECT_FALSE(Request::make("GET", "/config").is_at_or_beneath("/config/api"));
}

TEST(RequestTest, HostIsTheHostHeadersWithoutItsPort) {
    Request request;

    EXPECT_EQ(request.host(), "");

    request.headers().set("Host", " Example.COM:8080 ");
    EXPECT_EQ(request.host(), "example.com");

    request.headers().set("Host", "[::1]:8080");
    EXPECT_EQ(request.host(), "::1");

    request.headers().set("Host", "[::1");
    EXPECT_EQ(request.host(), "");
}

TEST(RequestTest, CarriesJsonWhateverParametersFollow) {
    EXPECT_TRUE(Request::make("PUT", "/", "1", "application/json").carries_json());
    EXPECT_TRUE(Request::make("PUT", "/", "1", "Application/JSON ; charset=utf-8").carries_json());
    EXPECT_FALSE(Request::make("PUT", "/", "1", "application/jsonp").carries_json());
    EXPECT_FALSE(Request::make("PUT", "/", "1").carries_json());
}

// NOLINTEND(bugprone-unchecked-optional-access)
