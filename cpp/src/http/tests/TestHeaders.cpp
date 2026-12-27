#include <gtest/gtest.h>
#include <cstddef>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "http/HeaderNames.hpp"
#include "http/Headers.hpp"
#include "http/tests/Fixtures.hpp"
#include "io/MeteredReader.hpp"

using fixtures::StringReader;
using http::content_length_header;
using http::content_type_header;
using http::Headers;
using io::LimitExceeded;
using std::invalid_argument;
using std::nullopt;
using std::optional;
using std::ostringstream;
using std::size_t;
using std::string;
using std::string_view;
using std::vector;

namespace {

// The headers at the start of text, or nothing if it ends before they do.
optional<Headers> headers_of(const string& text) {
    StringReader reader(text);

    return Headers::read(reader);
}

// Whether Headers::read() turns down text as invalid.
bool refused(const string& text) {
    try {
        (void)headers_of(text);
    } catch (const invalid_argument&) {
        return true;
    }

    return false;
}

// Whether a Content-Length of length is turned down as not a length.
bool length_refused(const string& length) {
    Headers headers;

    headers.set("Content-Length", length);

    try {
        (void)headers.body_length(Headers::default_body_bytes);
    } catch (const invalid_argument&) {
        return true;
    }

    return false;
}

// Whether headers, with one of key and value among them, write whole.
bool writes_whole(string_view key, string_view value) {
    Headers headers;

    headers.set("Accept", "*/*");
    headers.set(key, value);
    return headers.writes_whole();
}

} // namespace

// The tests read optionals after ASSERT_TRUE(x.has_value()), which this
// check does not follow, or with value(), whose exception gtest reports as
// a failure.
// NOLINTBEGIN(bugprone-unchecked-optional-access)

// Names and values are given as views, as the names of headers are constants.
TEST(HeadersTest, NamesAndValuesAreViews) {
    constexpr string_view longer = "application/json; charset=utf-8";
    const auto media_type = longer.substr(0, longer.find(';'));
    Headers headers;

    headers.set(content_type_header, "text/plain");
    headers.set(content_type_header, media_type);
    EXPECT_EQ(headers.to_string(), "Content-Type: application/json\r\n\r\n");

    headers.remove(content_length_header);
    EXPECT_EQ(headers.size(), 1U);

    headers.remove(content_type_header);
    EXPECT_TRUE(headers.empty());
}

TEST(HeadersTest, ConstructorsAndBasicAccessors) {
    // Default constructor (empty state)
    Headers headers;
    EXPECT_TRUE(headers.empty());
    EXPECT_EQ(headers.size(), 0U);
    EXPECT_FALSE(headers.has("Content-Type"));

    // Set and case-insensitive retrieval
    headers.set("Content-Type", "application/json");
    EXPECT_FALSE(headers.empty());
    EXPECT_EQ(headers.size(), 1U);
    EXPECT_TRUE(headers.has("content-type")); // Case-insensitive check
    EXPECT_TRUE(headers.has("CONTENT-TYPE"));

    auto value = headers.get("CONTENT-TYPE");
    ASSERT_TRUE(value.has_value());
    EXPECT_EQ(value.value(), "application/json");

    // Overloaded get with default value
    EXPECT_EQ(headers.get("X-Missing", "default-val"), "default-val");
    EXPECT_EQ(headers.get("Content-Type", "default-val"), "application/json");

    // Removal and clearing
    headers.remove("content-type");
    EXPECT_TRUE(headers.empty());

    headers.set("Host", "localhost");
    headers.set("Connection", "keep-alive");
    EXPECT_EQ(headers.size(), 2U);
    headers.clear();
    EXPECT_TRUE(headers.empty());
}

TEST(HeadersTest, EqualityAndSerialization) {
    Headers headers;
    headers.set("Server", "CustomCppServer");
    headers.set("Content-Length", "1024");

    Headers recased_headers;
    // Key storage order / capitalization difference check if map handles it
    recased_headers.set("content-length", "1024");
    recased_headers.set("server", "CustomCppServer");

    EXPECT_TRUE(headers == recased_headers);

    recased_headers.set("X-Extra", "foo");
    EXPECT_TRUE(headers != recased_headers);

    // Test serialization output format
    const string serialized = headers.to_string();
    // Headers are stored in sorted order due to std::map
    const string expected = "Content-Length: 1024\r\nServer: CustomCppServer\r\n\r\n";
    EXPECT_EQ(serialized, expected);
}

TEST(HeadersTest, ReadToTheBlankLine) {
    const auto headers = headers_of(
        "Host: example.com\r\n"
        "User-Agent: CppClient/1.0\r\n"
        "Accept: */*\r\n"
        "\r\n"
        "Not: a header");

    ASSERT_TRUE(headers.has_value());
    EXPECT_EQ(headers->size(), 3U);
    EXPECT_EQ(headers->get("host"), "example.com");
    EXPECT_EQ(headers->get("user-agent"), "CppClient/1.0");
    EXPECT_EQ(headers->get("accept"), "*/*");
}

TEST(HeadersTest, ReadOfHeadersCutShortIsNothing) {
    EXPECT_FALSE(headers_of("").has_value());
    EXPECT_FALSE(headers_of("Host: example.com\r\n").has_value());
    EXPECT_FALSE(headers_of("Host: example.com\r\n\r").has_value());
}

TEST(HeadersTest, ContinuationLinesAndEdgeCases) {
    // Test header folding / continuation lines (OBS-fold)
    const auto folded = headers_of(
        "Subject: This is a long\r\n"
        " continuation line header\r\n"
        "\r\n");

    ASSERT_TRUE(folded.has_value());
    EXPECT_EQ(folded->get("subject"), "This is a long continuation line header");

    // Missing colon
    EXPECT_TRUE(refused("MalformedHeaderWithoutColon\r\n\r\n"));

    // Continuation line without preceding header
    EXPECT_TRUE(refused(" Leading continuation line\r\n\r\n"));
}

// A CR ends a line only with the LF after it. One alone could split the line
// in two where it is written out again (RFC 9112 §2.2).
TEST(HeadersTest, CarriageReturnWithinALineIsRefused) {
    EXPECT_TRUE(refused("Host: local\rhost\r\n\r\n"));
    EXPECT_TRUE(refused("Host: localhost\r\r\n\r\n"));
    EXPECT_TRUE(refused("Host: localhost\r\n\r\r\n"));
}

TEST(HeadersTest, HelperUtilities) {
    // Trim trailing carriage return
    EXPECT_EQ(Headers::trim_trailing_cr("hello\r"), "hello");
    EXPECT_EQ(Headers::trim_trailing_cr("hello"), "hello");
    EXPECT_EQ(Headers::trim_trailing_cr(""), "");

    // Trim whitespace
    EXPECT_EQ(Headers::trim_whitespace("   trimmed   "), "trimmed");
    EXPECT_EQ(Headers::trim_whitespace("\t\tval"), "val");

    // Continuation checker
    EXPECT_TRUE(Headers::is_continuation_line(" leading space"));
    EXPECT_TRUE(Headers::is_continuation_line("\tleading tab"));
    EXPECT_FALSE(Headers::is_continuation_line("Normal-Header: value"));

    // Parse single header line
    string key;
    string value;
    const bool success = Headers::parse_header_line("Content-Type:   text/html ", key, value);
    EXPECT_TRUE(success);
    EXPECT_EQ(key, "Content-Type");
    EXPECT_EQ(value, "text/html");

    const bool fail_success = Headers::parse_header_line("InvalidLine", key, value);
    EXPECT_FALSE(fail_success);
}

TEST(HeadersTest, ContinuationAddsNoSpaces) {
    // A continuation line of only spaces adds nothing, and one onto an empty
    // value adds its text alone, so the value reads back as written.
    const auto headers = headers_of(
        "Blank: value\r\n"
        "   \r\n"
        "Empty:\r\n"
        " more\r\n"
        "\r\n");

    ASSERT_TRUE(headers.has_value());
    EXPECT_EQ(headers->get("blank"), "value");
    EXPECT_EQ(headers->get("empty"), "more");
    EXPECT_EQ(headers_of(headers->to_string()), headers);
}

// NOLINTEND(bugprone-unchecked-optional-access)

TEST(HeadersTest, MissingHeaderIsNothing) {
    const Headers headers;

    EXPECT_EQ(headers.get("Host"), nullopt);
}

TEST(HeadersTest, HasAnOptionItsListNames) {
    Headers headers;

    for (const auto* const list :
         {"close", "Close", "close, Upgrade", "Upgrade,close", "Upgrade , \tCLOSE ,TE", ",close"}) {
        headers.set("Connection", list);
        EXPECT_TRUE(headers.has_option("connection", "close")) << list;
    }
}

TEST(HeadersTest, HasNoOptionItsListDoesNotName) {
    Headers headers;

    EXPECT_FALSE(headers.has_option("Connection", "close"));

    for (const auto* const list :
         {"", ",", "keep-alive", "closed", "clos", "close Upgrade", "Upgrade, not-close"}) {
        headers.set("Connection", list);
        EXPECT_FALSE(headers.has_option("Connection", "close")) << list;
    }

    // Another header's list is not looked in.
    headers.set("Upgrade", "close");
    EXPECT_FALSE(headers.has_option("Connection", "close"));
}

TEST(HeadersTest, MovedHeadersKeepTheirValues) {
    Headers headers;
    headers.set("Host", "localhost");

    const Headers moved(std::move(headers));

    EXPECT_EQ(moved.get("host"), "localhost");
}

// Headers of the same size differ by a key or by a value.
TEST(HeadersTest, UnequalKeysOrValues) {
    Headers headers;
    headers.set("Host", "localhost");
    Headers other_key;
    other_key.set("Server", "localhost");
    Headers other_value;
    other_value.set("Host", "example.com");

    EXPECT_NE(headers, other_key);
    EXPECT_NE(other_key, headers);
    EXPECT_NE(headers, other_value);
}

TEST(HeadersTest, EmptyLineContinuesNothing) {
    EXPECT_FALSE(Headers::is_continuation_line(""));
}

TEST(HeadersTest, WrittenToAStream) {
    Headers headers;
    headers.set("Host", "localhost");
    ostringstream out_stream;

    out_stream << headers;

    EXPECT_EQ(out_stream.str(), "Host: localhost\r\n\r\n");
}

TEST(HeadersTest, AddsEachLineToTheHeaderItBelongsTo) {
    Headers headers;

    EXPECT_EQ(Headers::add_header_line("", "Host", headers), "");
    EXPECT_EQ(Headers::add_header_line("Host: localhost", "", headers), "Host");
    EXPECT_EQ(Headers::add_header_line(" more", "Host", headers), "Host");
    EXPECT_EQ(headers.get("host"), "localhost more");
}

// A continuation is refused when the header it continues is not there.
TEST(HeadersTest, ContinuationOfAMissingHeaderIsRefused) {
    Headers headers;

    EXPECT_THROW((void)Headers::add_header_line(" more", "Host", headers),
                 invalid_argument);
}

TEST(HeadersTest, BodyLengthIsTheContentLength) {
    constexpr size_t most_bytes = 5;
    Headers headers;

    EXPECT_EQ(headers.body_length(most_bytes), 0U);

    headers.set("Content-Length", "5");
    EXPECT_EQ(headers.body_length(most_bytes), 5U);
    EXPECT_THROW((void)headers.body_length(most_bytes - 1), LimitExceeded);

    // Too large to hold, so larger than any limit.
    headers.set("Content-Length", "99999999999999999999999");
    EXPECT_THROW((void)headers.body_length(most_bytes), LimitExceeded);
}

// A length is digits alone (RFC 9110 §8.6), as anything else leaves where
// the body ends in doubt.
TEST(HeadersTest, BodyLengthNotDigitsIsRefused) {
    for (const auto* const length : {"", "five", "-5", "+5", "5 5", "5, 5", "0x5"}) {
        EXPECT_TRUE(length_refused(length)) << length;
    }
}

// Where a body sent in chunks ends is not known, whatever length is given.
TEST(HeadersTest, BodyLengthWithATransferEncodingIsRefused) {
    Headers headers;

    headers.set("Transfer-Encoding", "chunked");
    headers.set("Content-Length", "5");

    EXPECT_THROW((void)headers.body_length(Headers::default_body_bytes),
                 Headers::TransferEncoded);
}

// The last field holds the rest of the text, spaces and all.
TEST(HeadersTest, SplitSpaces) {
    constexpr size_t three_fields = 3;
    using Fields = vector<string_view>;

    EXPECT_EQ(Headers::split_spaces("GET / HTTP/1.1 extra", three_fields),
              (Fields{"GET", "/", "HTTP/1.1 extra"}));
    EXPECT_EQ(Headers::split_spaces("GET   ", three_fields), (Fields{"GET"}));
    EXPECT_EQ(Headers::split_spaces("GET /   ", three_fields), (Fields{"GET", "/"}));
    EXPECT_EQ(Headers::split_spaces("", three_fields), Fields{});
    EXPECT_EQ(Headers::split_spaces("GET / HTTP/1.1", 0), Fields{});
}

TEST(HeadersTest, SaysAValueInAnyCaseAndSpacing) {
    Headers headers;

    headers.set("Sec-Fetch-Mode", " Navigate ");

    EXPECT_TRUE(headers.says("sec-fetch-mode", "navigate"));
    EXPECT_FALSE(headers.says("Sec-Fetch-Mode", "cors"));
    EXPECT_FALSE(headers.says("Sec-Fetch-Dest", "navigate"));
    EXPECT_FALSE(headers.says("Sec-Fetch-Dest", ""));
}

// A header that would write as more than its own line, or as none, could end
// the headers early, or add another.
TEST(HeadersTest, WritesWholeOnlyWhenEachIsALine) {
    EXPECT_TRUE(Headers().writes_whole());
    EXPECT_TRUE(writes_whole("X-Note", "a: b"));
    EXPECT_TRUE(writes_whole("X-Note", ""));
    EXPECT_FALSE(writes_whole("X-Note", "a\r\nX-Other: b"));
    EXPECT_FALSE(writes_whole("X-Note", "a\nb"));
    EXPECT_FALSE(writes_whole("X-Note", "a\rb"));
}

TEST(HeadersTest, WritesWholeOnlyWhenEachNameIsAToken) {
    EXPECT_FALSE(writes_whole("X Note", "a"));
    EXPECT_FALSE(writes_whole("X-Note\r\nX-Other", "a"));
    EXPECT_FALSE(writes_whole("X-Note:a", "b"));
    EXPECT_FALSE(writes_whole("", "a"));
}
