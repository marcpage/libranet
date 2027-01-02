#include <gtest/gtest.h>
#include <chrono>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "api/SignedContent.hpp"
#include "bundle/FileReader.hpp"
#include "crypto/Base64.hpp"
#include "crypto/ISignKey.hpp"
#include "http/Response.hpp"
#include "http/ResponseCode.hpp"
#include "msg/Channel.hpp"
#include "msg/Message.hpp"
#include "storage/Arrivals.hpp"
#include "storage/DataDir.hpp"
#include "storage/DataNotFound.hpp"
#include "storage/DataRequested.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"
#include "storage/ShunnedContent.hpp"
#include "storage/Zlib.hpp"
#include "storage/tests/Fixtures.hpp"
#include "types/Constants.hpp"
#include "types/Converter.hpp"
#include "types/Json.hpp"

using api::SignedContent;
using bundle::FileReader;
using crypto::Base64;
using crypto::ISignKey;
using fixtures::ScratchDirectory;
using http::Response;
using http::ResponseCode;
using msg::Channel;
using std::invalid_argument;
using std::make_shared;
using std::optional;
using std::string;
using std::string_view;
using std::vector;
using storage::Arrivals;
using storage::DataDir;
using storage::DataNotFound;
using storage::DataRequested;
using storage::IDataSource;
using storage::Identifier;
using storage::ShunnedContent;
using storage::Zlib;
using testing::Test;
using types::Converter;
using types::Json;
using types::max_decompressed_content_size;
using namespace std::chrono_literals;
using namespace std::string_literals;

// The tests only take DataNotFound and DataRequested, which SignedContent
// posts from another file, so nothing here would make their messages' virtual
// to_string(), which next<>() casts to.
template class msg::Message<DataNotFound>;
template class msg::Message<DataRequested>;

namespace {

using Status = ResponseCode::Status;

constexpr string_view unusable_bundle = "https://libranet.org/problems/unusable-bundle";
constexpr string_view invalid_signature =
    "https://libranet.org/problems/invalid-bundle-signature";

// Spaced as no JSON the node writes is, so that anything but the text signed
// shows.
constexpr string_view contents = "{ \"name\" :\"Zoe\",\n\"version\": 1 }";

FileReader::Settings waiting(FileReader::Milliseconds wait_ms,
                             FileReader::Milliseconds retry_after_ms) {
    FileReader::Settings settings;

    settings.part_wait_ms = wait_ms;
    settings.retry_after_ms = retry_after_ms;
    return settings;
}

Identifier identifier_of(string_view text) {
    return Identifier::of(Converter::bytes_of(text));
}

// Reads and checks what a store of its own holds, waiting for nothing it
// lacks.
class SignedContentTest : public Test {
protected:
    // Stores text, compressed when that is asked for.
    [[nodiscard]] Identifier put(string_view text, bool compressed = false) const {
        const auto content = Converter::bytes_of(text);
        const auto identifier = Identifier::of(content);

        m_store->put(identifier, compressed ? Zlib::compress(content, Zlib::max_level) : content);
        return identifier;
    }

    // Has the store hold the key the bundle is signed with.
    void hold_the_key() const {
        (void)put(m_key->public_pem());
    }

    [[nodiscard]] Identifier signer() const {
        return identifier_of(m_key->public_pem());
    }

    // The signed bundle whose contents are signed_text, signed as contents is.
    [[nodiscard]] string bundle(string_view signed_text = contents) const {
        const Json signed_bundle(Json::Object{
            {"signer", signer().to_string()},
            {"algorithm", "sha256"},
            {"hash", identifier_of(contents).hash()},
            {"signature", Base64::encode(m_key->sign(contents))},
            {"contents", Json(signed_text)},
        });

        return signed_bundle.to_string();
    }

    // What answers for text, read for identifier, with no time to wait.
    [[nodiscard]] Response answer(const Identifier& identifier, string_view text) const {
        Response response;

        m_signed_content.answer(identifier, text, m_signed_content.deadline_from_now(), response);
        return response;
    }

    // What is read for identifier, with no time to wait.
    [[nodiscard]] optional<string> read(const Identifier& identifier, Response& response) const {
        return m_signed_content.read(identifier, m_signed_content.deadline_from_now(), response);
    }

    [[nodiscard]] const IDataSource::Ptr& store() const noexcept {
        return m_store;
    }

    [[nodiscard]] Arrivals& arrivals() noexcept {
        return m_arrivals;
    }

private:
    ScratchDirectory m_directory;
    IDataSource::Ptr m_store = DataDir::create(m_directory.path());
    ISignKey::Ptr m_key = ISignKey::Ed25519();
    Arrivals m_arrivals;
    SignedContent m_signed_content =
        SignedContent(m_store, m_arrivals, max_decompressed_content_size, waiting(0ms, 5s));
};

// Whether response is a problem of type, with 400.
bool is_refused(const Response& response, string_view type) {
    return Status::BadRequest == response.code()
           && Json::parse(response.body()).at("type") == Json(type);
}

} // namespace

// The tests read optionals after ASSERT_TRUE(x.has_value()), which this
// check does not follow.
// NOLINTBEGIN(bugprone-unchecked-optional-access)

// An encrypted block is read before anyone knows what it holds.
TEST_F(SignedContentTest, WhateverIsStoredIsReadUpToItsLastNullByte) {
    Response response;

    EXPECT_EQ(read(put("not\0signed\0nonce"s), response), "not\0signed"s);
    EXPECT_EQ(read(put("no nonce"), response), "no nonce");
    EXPECT_EQ(read(put("compressed\0nonce"s, true), response), "compressed");
    EXPECT_TRUE(response.body().empty());
}

TEST_F(SignedContentTest, EachReadIsPostedAsRequested) {
    const auto identifier = put("held");
    Channel requested(DataRequested::name);
    Response response;

    (void)read(identifier, response);

    const auto posted = requested.next<DataRequested>(0ms);

    ASSERT_TRUE(posted.has_value());
    EXPECT_EQ(posted->identifier.to_string(), identifier.to_string());
    EXPECT_TRUE(requested.empty());
}

TEST_F(SignedContentTest, WhatIsNotStoredIsAskedForAndUnavailable) {
    const auto identifier = identifier_of("not held");
    Channel not_found(DataNotFound::name);
    Response response;

    EXPECT_FALSE(read(identifier, response).has_value());

    const auto posted = not_found.next<DataNotFound>(0ms);

    ASSERT_TRUE(posted.has_value());
    EXPECT_EQ(posted->identifier.to_string(), identifier.to_string());
    EXPECT_EQ(response.status_code(), 503);
    EXPECT_EQ(response.headers().get("Retry-After"), "5");
}

TEST_F(SignedContentTest, WhatIsStoredMustBeTheContentNamed) {
    const auto identifier = identifier_of("other");
    Response response;

    store()->put(identifier, Converter::bytes_of("held"));

    EXPECT_FALSE(read(identifier, response).has_value());
    EXPECT_TRUE(is_refused(response, unusable_bundle));
}

// As one that was in an encrypted block, whose own identifier is answered.
TEST_F(SignedContentTest, BundleNeedNotBeWhatTheIdentifierNames) {
    const auto identifier = identifier_of("an encrypted block");

    hold_the_key();

    const auto response = answer(identifier, bundle());

    EXPECT_EQ(response.status_code(), 200);
    EXPECT_EQ(response.headers().get("Cache-Control"), "public, max-age=31536000, immutable");
    EXPECT_EQ(Json::parse(response.body()), Json(Json::Object{
                                                {"id", identifier.to_string()},
                                                {"signer", signer().to_string()},
                                                {"contents", Json(contents)},
                                            }));
}

TEST_F(SignedContentTest, WhatDoesNotCheckIsRefused) {
    const auto identifier = identifier_of("an encrypted block");

    hold_the_key();

    EXPECT_TRUE(is_refused(answer(identifier, "not a bundle"), unusable_bundle));
    EXPECT_TRUE(is_refused(answer(identifier, bundle("changed")), invalid_signature));
}

TEST_F(SignedContentTest, SignersKeyNotStoredIsAskedForAndUnavailable) {
    Channel not_found(DataNotFound::name);

    const auto response = answer(identifier_of("an encrypted block"), bundle());
    const auto posted = not_found.next<DataNotFound>(0ms);

    ASSERT_TRUE(posted.has_value());
    EXPECT_EQ(posted->identifier.to_string(), signer().to_string());
    EXPECT_EQ(response.status_code(), 503);
    EXPECT_EQ(response.headers().get("Retry-After"), "5");
}

// The deadline is the caller's, so that a block and a key are waited for no
// longer than one request may wait.
TEST_F(SignedContentTest, NothingIsWaitedForPastTheDeadlineGiven) {
    constexpr auto patience = 30s;
    const SignedContent patient(store(), arrivals(), max_decompressed_content_size,
                                waiting(patience, patience));
    const auto now = SignedContent::Clock::now();
    Response read;
    Response answered;

    EXPECT_GE(patient.deadline_from_now(), now + patience);
    EXPECT_FALSE(patient.read(identifier_of("not held"), now, read).has_value());
    patient.answer(signer(), bundle(), now, answered);

    EXPECT_EQ(read.status_code(), 503);
    EXPECT_EQ(answered.status_code(), 503);
    EXPECT_LT(SignedContent::Clock::now(), now + patience);
}

// Held or not, neither is waited for.
TEST_F(SignedContentTest, ShunnedContentAndSignersKeyAreNotFound) {
    constexpr auto patience = 30s;
    const auto identifier = put(bundle());
    auto settings = waiting(patience, patience);

    hold_the_key();
    settings.shunned = make_shared<ShunnedContent>(
        vector{identifier, identifier_of("not held"), signer()});

    const SignedContent shunning(store(), arrivals(), max_decompressed_content_size, settings);
    const auto deadline = shunning.deadline_from_now();
    const Channel not_found(DataNotFound::name);

    for (const auto& shunned : {identifier, identifier_of("not held")}) {
        Response response;

        EXPECT_FALSE(shunning.read(shunned, deadline, response).has_value());
        EXPECT_EQ(response.status_code(), 404);
    }

    Response response;

    shunning.answer(identifier_of("an encrypted block"), bundle(), deadline, response);

    EXPECT_EQ(response.status_code(), 404);
    EXPECT_LT(SignedContent::Clock::now(), deadline);
    EXPECT_TRUE(not_found.empty());
}

TEST_F(SignedContentTest, NeedsAStoreAndTimesToWaitAndRetryAfter) {
    constexpr auto limit = max_decompressed_content_size;

    EXPECT_THROW(SignedContent(nullptr, arrivals(), limit, waiting(0ms, 0ms)), invalid_argument);
    EXPECT_THROW(SignedContent(store(), arrivals(), limit, waiting(-1ms, 0ms)), invalid_argument);
    EXPECT_THROW(SignedContent(store(), arrivals(), limit, waiting(0ms, -1ms)), invalid_argument);
    EXPECT_NO_THROW(SignedContent(store(), arrivals(), limit, waiting(0ms, 0ms)));
}

// NOLINTEND(bugprone-unchecked-optional-access)
