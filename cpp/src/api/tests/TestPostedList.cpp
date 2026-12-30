#include <gtest/gtest.h>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "api/PostedList.hpp"
#include "api/tests/Fixtures.hpp"
#include "http/Request.hpp"
#include "http/Response.hpp"
#include "net/Address.hpp"
#include "protocol/NodeList.hpp"
#include "protocol/SeekList.hpp"
#include "storage/Zlib.hpp"
#include "types/Constants.hpp"
#include "types/Converter.hpp"
#include "types/Json.hpp"
#include "web/ConnectionInfo.hpp"

using api::PostedList;
using fixtures::problem_type;
using fixtures::request_of;
using fixtures::unsigned_connection;
using fixtures::with_signature;
using http::Request;
using http::Response;
using net::Address;
using protocol::NodeList;
using protocol::SeekList;
using std::optional;
using std::size_t;
using std::string;
using std::string_view;
using storage::Zlib;
using types::Converter;
using types::Json;
using types::max_decompressed_list_size;
using web::ConnectionInfo;

namespace {

// Where a connection came from, and the address of this machine it reached:
// addresses set aside for documentation (RFC 5737).
constexpr string_view remote_host = "192.0.2.1";
constexpr Address::Port remote_port = 50'000;
constexpr string_view local_host = "198.51.100.1";
constexpr Address::Port local_port = 8'080;

constexpr string_view seek_list_text = R"({"data":[],"search":["2cf2"]})";

// The List that body, posted, holds, decompressed to no more than
// max_decompressed_list_bytes, with what it is answered in response.
template<typename List>
optional<List> posted(string body, Response& response,
                      size_t max_decompressed_list_bytes = max_decompressed_list_size) {
    const ConnectionInfo connection(Address(remote_host, remote_port),
                                    Address(local_host, local_port));
    Request request;

    request.set_method("POST");
    request.set_body(std::move(body));
    return PostedList::read<List>(with_signature(request), response, connection,
                                  max_decompressed_list_bytes);
}

// What the problem a response describes says as its member.
string problem_member(const Response& response, const string& member) {
    return Json::parse(response.body()).at(member).string();
}

} // namespace

// The tests read optionals after ASSERT_TRUE(x.has_value()), which this
// check does not follow.
// NOLINTBEGIN(bugprone-unchecked-optional-access)

TEST(PostedListTest, ListIsReadAndNotAnswered) {
    Response response;

    const auto list = posted<SeekList>(string(seek_list_text), response);

    ASSERT_TRUE(list.has_value());
    EXPECT_EQ(list->search().size(), 1);
    EXPECT_EQ(response.to_string(), Response().to_string());
}

// A list must be signed (HandshakeProtocol §2.1), and is not looked at when
// it is not.
TEST(PostedListTest, UnsignedListIsUnauthorized) {
    for (const auto* const body : {R"({"data":[],"search":["2cf2"]})", "not a list"}) {
        Response response;

        EXPECT_FALSE(PostedList::read<SeekList>(request_of("POST", "/data/seek", body), response,
                                                unsigned_connection(), max_decompressed_list_size)
                         .has_value())
            << body;
        EXPECT_EQ(response.status_code(), 401) << body;
        EXPECT_EQ(problem_type(response), "https://libranet.org/problems/signature-required")
            << body;
    }
}

// The answer says what is wrong with the body, as its kind of list puts it
// (HttpApi §10.5).
TEST(PostedListTest, BodyThatIsNoListIsBadRequest) {
    Response seek_response;
    Response node_response;

    EXPECT_FALSE(posted<SeekList>("[]", seek_response).has_value());
    EXPECT_FALSE(posted<NodeList>("[]", node_response).has_value());
    EXPECT_EQ(seek_response.status_code(), 400);
    EXPECT_EQ(problem_member(seek_response, "type"),
              "https://libranet.org/problems/invalid-list");
    EXPECT_EQ(problem_member(seek_response, "detail"), "A seek list must be a JSON object");
    EXPECT_EQ(node_response.status_code(), 400);
    EXPECT_EQ(problem_member(node_response, "detail"),
              "A node list must be an object holding a \"nodes\" object");
}

TEST(PostedListTest, ListTooLargeOnceDecompressedIsBadRequest) {
    const auto compressed =
        Converter::text_of(Zlib::compress(Converter::bytes_of(seek_list_text), Zlib::max_level));
    Response response;
    Response refusal;

    EXPECT_TRUE(posted<SeekList>(compressed, response, seek_list_text.size()).has_value());
    EXPECT_FALSE(posted<SeekList>(compressed, refusal, seek_list_text.size() - 1).has_value());
    EXPECT_EQ(refusal.status_code(), 400);
}

// NOLINTEND(bugprone-unchecked-optional-access)
