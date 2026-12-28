#include <gtest/gtest.h>
#include <chrono>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "api/SignedHandler.hpp"
#include "crypto/Base64.hpp"
#include "crypto/ISignKey.hpp"
#include "http/Request.hpp"
#include "http/Response.hpp"
#include "http/ResponseCode.hpp"
#include "msg/Channel.hpp"
#include "msg/Message.hpp"
#include "net/Address.hpp"
#include "storage/DataNotFound.hpp"
#include "storage/DataRequested.hpp"
#include "storage/Identifier.hpp"
#include "storage/MemorySource.hpp"
#include "storage/Zlib.hpp"
#include "types/Constants.hpp"
#include "types/Converter.hpp"
#include "types/Json.hpp"
#include "web/ConnectionInfo.hpp"

using api::SignedHandler;
using crypto::Base64;
using crypto::ISignKey;
using http::Request;
using http::Response;
using http::ResponseCode;
using msg::Channel;
using net::Address;
using std::invalid_argument;
using std::make_shared;
using std::shared_ptr;
using std::string;
using std::string_view;
using storage::DataNotFound;
using storage::DataRequested;
using storage::Identifier;
using storage::MemorySource;
using storage::Zlib;
using testing::Test;
using types::Converter;
using types::Json;
using types::max_decompressed_content_size;
using web::ConnectionInfo;
using namespace std::chrono_literals;
using namespace std::string_literals;

// The tests only take DataNotFound and DataRequested, which the handler posts
// from another file, so nothing here would make their messages' virtual
// to_string(), which next<>() casts to.
template class msg::Message<DataNotFound>;
template class msg::Message<DataRequested>;

namespace {

using Status = ResponseCode::Status;

constexpr auto max_decompressed_content_bytes = max_decompressed_content_size;
constexpr auto retry_after = 5s;

constexpr string_view unusable_bundle = "https://libranet.org/problems/unusable-bundle";
constexpr string_view invalid_signature =
    "https://libranet.org/problems/invalid-bundle-signature";

// Spaced as no JSON the node writes is, and beyond ASCII, so that anything
// but the text signed shows.
constexpr string_view contents = "{ \"name\" :\"Zo\u00eb \U0001f3ac\",\n\"version\": 1 }";

// Asks a handler over a store of its own for what a key of its own signs.
class SignedHandlerTest : public Test {
protected:
    [[nodiscard]] Identifier put(string_view text) const {
        const auto content = Converter::bytes_of(text);
        const auto identifier = Identifier::of(content);

        m_store->put(identifier, content);
        return identifier;
    }

    // Has the store hold the key the bundles are signed with.
    void hold_the_key() const {
        (void)put(m_key->public_pem());
    }

    [[nodiscard]] Identifier signer() const {
        return Identifier::of(Converter::bytes_of(m_key->public_pem()));
    }

    // A signed bundle of contents (BundleSpecification §5).
    [[nodiscard]] Json bundle() const {
        const auto hash = Identifier::of(Converter::bytes_of(contents)).hash();

        return Json::Object{
            {"signer", signer().to_string()},
            {"algorithm", "sha256"},
            {"hash", hash},
            {"signature", Base64::encode(m_key->sign(contents))},
            {"contents", Json(contents)},
        };
    }

    // What handler answers method of uri with, on a connection that carries no
    // node's signature.
    [[nodiscard]] static Response answer(const SignedHandler& handler, string method,
                                         string uri) {
        const ConnectionInfo connection(Address("192.0.2.1", 50'000),
                                        Address("198.51.100.1", 8'080));
        Request request;
        Response response;

        request.set_method(std::move(method));
        request.set_uri(std::move(uri));
        handler(request, response, connection);
        return response;
    }

    [[nodiscard]] Response get(const string& uri) const {
        return answer(m_handler, "GET", uri);
    }

    [[nodiscard]] Response check(const Identifier& identifier) const {
        return get("/data/signed/" + identifier.to_string());
    }

    [[nodiscard]] const shared_ptr<MemorySource>& store() const noexcept {
        return m_store;
    }

private:
    shared_ptr<MemorySource> m_store = make_shared<MemorySource>();
    ISignKey::Ptr m_key = ISignKey::Ed25519();
    SignedHandler m_handler{m_store, max_decompressed_content_bytes, retry_after};
};

bool is_served(const Response& response) {
    return Status::Ok == response.code()
           && Json::parse(response.body()).at("contents") == Json(contents);
}

// Whether response is a problem of type, with 400.
bool is_refused(const Response& response, string_view type) {
    return Status::BadRequest == response.code()
           && Json::parse(response.body()).at("type") == Json(type);
}

} // namespace

// The tests read optionals after ASSERT_TRUE(x.has_value()), which this
// check does not follow.
// NOLINTBEGIN(bugprone-unchecked-optional-access)

TEST_F(SignedHandlerTest, SignedContentThatChecksIsServed) {
    hold_the_key();

    const auto identifier = put(bundle().to_string());
    const auto response = check(identifier);

    EXPECT_EQ(response.status_code(), 200);
    EXPECT_EQ(response.headers().get("Content-Type"), "application/json");
    EXPECT_EQ(response.headers().get("Cache-Control"), "public, max-age=31536000, immutable");
    EXPECT_EQ(Json::parse(response.body()), Json(Json::Object{
                                                {"id", identifier.to_string()},
                                                {"signer", signer().to_string()},
                                                {"contents", Json(contents)},
                                            }));
}

// The nonce, after the last null byte, is no part of a drop's content
// (HttpApi §9).
TEST_F(SignedHandlerTest, DropIsReadUpToItsLastNullByte) {
    hold_the_key();

    EXPECT_TRUE(is_served(check(put(bundle().to_string() + "\0nonce"s))));
    EXPECT_TRUE(is_served(check(put(bundle().to_string() + "\0"s))));
    EXPECT_TRUE(is_refused(check(put(bundle().to_string() + "\0more\0nonce"s)), unusable_bundle));
}

TEST_F(SignedHandlerTest, DropStoredCompressedIsRead) {
    const auto drop = Converter::bytes_of(bundle().to_string() + "\0nonce"s);
    const auto identifier = Identifier::of(drop);

    hold_the_key();
    store()->put(identifier, Zlib::compress(drop, Zlib::max_level));

    EXPECT_TRUE(is_served(check(identifier)));
}

TEST_F(SignedHandlerTest, ContentNotHeldIsAskedFor) {
    const auto identifier = Identifier::of(Converter::bytes_of("not held"));
    Channel not_found(DataNotFound::name);

    const auto response = check(identifier);
    const auto posted = not_found.next<DataNotFound>(0ms);

    EXPECT_EQ(response.status_code(), 503);
    EXPECT_EQ(response.headers().get("Retry-After"), "5");
    EXPECT_EQ(Json::parse(response.body()).at("type").string(),
              "https://libranet.org/problems/content-unavailable");
    ASSERT_TRUE(posted.has_value());
    EXPECT_EQ(posted->identifier.to_string(), identifier.to_string());
    EXPECT_TRUE(not_found.empty());
}

TEST_F(SignedHandlerTest, SignersKeyNotHeldIsAskedFor) {
    const auto identifier = put(bundle().to_string());
    Channel not_found(DataNotFound::name);

    const auto response = check(identifier);
    const auto posted = not_found.next<DataNotFound>(0ms);

    EXPECT_EQ(response.status_code(), 503);
    EXPECT_EQ(response.headers().get("Retry-After"), "5");
    ASSERT_TRUE(posted.has_value());
    EXPECT_EQ(posted->identifier.to_string(), signer().to_string());
    EXPECT_TRUE(not_found.empty());

    hold_the_key();
    EXPECT_TRUE(is_served(check(identifier)));
}

TEST_F(SignedHandlerTest, ContentThatIsNotASignedBundleIsRefused) {
    Channel not_found(DataNotFound::name);

    EXPECT_TRUE(is_refused(check(put("hello")), unusable_bundle));
    EXPECT_TRUE(is_refused(check(put("")), unusable_bundle));
    EXPECT_TRUE(is_refused(check(put(R"({"version": 1, "contents": []})")), unusable_bundle));
    EXPECT_TRUE(not_found.empty());
}

TEST_F(SignedHandlerTest, WhatIsStoredMustBeTheContentNamed) {
    const auto identifier = Identifier::of(Converter::bytes_of("other"));

    hold_the_key();
    store()->put(identifier, Converter::bytes_of(bundle().to_string()));

    EXPECT_TRUE(is_refused(check(identifier), unusable_bundle));
}

TEST_F(SignedHandlerTest, ContentDecompressesToNoMoreThanTheLimit) {
    const auto content = Converter::bytes_of(bundle().to_string());
    const auto identifier = Identifier::of(content);
    const auto uri = "/data/signed/" + identifier.to_string();
    const SignedHandler roomy(store(), content.size(), retry_after);
    const SignedHandler cramped(store(), content.size() - 1, retry_after);

    hold_the_key();
    store()->put(identifier, Zlib::compress(content, Zlib::max_level));

    EXPECT_TRUE(is_served(answer(roomy, "GET", uri)));
    EXPECT_TRUE(is_refused(answer(cramped, "GET", uri), unusable_bundle));
}

TEST_F(SignedHandlerTest, WhatDoesNotCheckIsRefused) {
    auto changed = bundle();
    auto unsigned_bundle = bundle();
    auto signed_by_no_key = bundle();

    hold_the_key();
    changed["contents"] = R"({"version": 2})";
    unsigned_bundle["signature"] = "";
    signed_by_no_key["signer"] = put("not a key").to_string();

    EXPECT_TRUE(is_refused(check(put(changed.to_string())), invalid_signature));
    EXPECT_TRUE(is_refused(check(put(unsigned_bundle.to_string())), invalid_signature));
    EXPECT_TRUE(is_refused(check(put(signed_by_no_key.to_string())), invalid_signature));
}

// So that what pages check is counted as wanted, as what they read is.
TEST_F(SignedHandlerTest, EachCheckIsPostedAsRequested) {
    const auto missing = Identifier::of(Converter::bytes_of("not held"));
    Channel requested(DataRequested::name);

    hold_the_key();

    const auto held = put(bundle().to_string());

    for (const auto& identifier : {missing, held}) {
        (void)check(identifier);
        const auto posted = requested.next<DataRequested>(0ms);

        ASSERT_TRUE(posted.has_value());
        EXPECT_EQ(posted->identifier.to_string(), identifier.to_string());
        EXPECT_TRUE(requested.empty());
    }
}

TEST_F(SignedHandlerTest, InvalidIdentifierIsBadRequest) {
    constexpr string_view invalid_address =
        "https://libranet.org/problems/invalid-content-address";
    const auto hash = signer().hash();
    Channel requested(DataRequested::name);

    EXPECT_TRUE(is_refused(get("/data/signed/sha256/x" + hash.substr(1)), invalid_address));
    EXPECT_TRUE(is_refused(get("/data/signed/sha256/" + hash.substr(1)), invalid_address));
    EXPECT_TRUE(is_refused(get("/data/signed/md5/" + hash), invalid_address));
    EXPECT_TRUE(requested.empty());
}

TEST_F(SignedHandlerTest, OtherPathsAreNotFound) {
    const auto identifier = signer().to_string();

    hold_the_key();

    for (const auto& uri : {
             "/data/signed"s,
             "/data/signed/"s,
             "/data/signed/sha256"s,
             "/data/signed/sha256/"s,
             "/data/signed//" + signer().hash(),
             "/data/signed/" + identifier + "/more",
             "/data/" + identifier,
         }) {
        EXPECT_EQ(get(uri).status_code(), 404) << uri;
    }
}

TEST_F(SignedHandlerTest, OtherMethodsAreNotAllowed) {
    const SignedHandler handler(store(), max_decompressed_content_bytes, retry_after);
    const auto uri = "/data/signed/" + signer().to_string();

    for (const auto* const method : {"HEAD", "POST", "PUT", "DELETE"}) {
        const auto response = answer(handler, method, uri);

        EXPECT_EQ(response.status_code(), 405) << method;
        EXPECT_EQ(response.headers().get("Allow"), "GET") << method;
    }
}

TEST_F(SignedHandlerTest, NeedsAStoreAndATimeToRetryAfter) {
    EXPECT_THROW(SignedHandler(nullptr, max_decompressed_content_bytes, retry_after),
                 invalid_argument);
    EXPECT_THROW(SignedHandler(store(), max_decompressed_content_bytes, -1ms), invalid_argument);
    EXPECT_NO_THROW(SignedHandler(store(), max_decompressed_content_bytes, 0ms));
}

// NOLINTEND(bugprone-unchecked-optional-access)
