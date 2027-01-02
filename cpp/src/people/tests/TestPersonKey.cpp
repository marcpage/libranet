#include <gtest/gtest.h>
#include <stdexcept>
#include <string>
#include <string_view>

#include "bundle/Protection.hpp"
#include "crypto/Base64.hpp"
#include "crypto/IMultiKey.hpp"
#include "crypto/ISignKey.hpp"
#include "people/PersonKey.hpp"
#include "storage/Identifier.hpp"
#include "types/Converter.hpp"
#include "types/Json.hpp"

using bundle::Protection;
using crypto::Base64;
using crypto::IMultiKey;
using crypto::ISignKey;
using people::PersonKey;
using std::invalid_argument;
using std::string;
using std::string_view;
using storage::Identifier;
using types::Converter;
using types::Json;

namespace {

using Key = Protection::Key;

// An identity block the Python node sealed, with its PersonKey, for "alice",
// and the id it gave the person.
constexpr Protection::Credentials alice{"alice", "correct horse battery staple"};
constexpr string_view alice_block =
    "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"
    "XyUJIABQVy1BUkdPTjJJRC1BRVMyNTYtQ0JD";
constexpr string_view alice_id =
    "sha256/6bfd24e934a3dbb2c960a9dadb9c6a08637cfcbd5702c7b958ceb738b2a81c35";
constexpr string_view alice_fallback =
    "sha256/73d325fa5eab5e58aaedd5872780ecb460de4018b8d714eecf4bf0153fef2356";

constexpr auto created = "2026-10-10T14:03:22Z";
constexpr auto some_id =
    "sha256/0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
constexpr auto other_id =
    "sha256/fedcba9876543210fedcba9876543210fedcba9876543210fedcba9876543210";

// One that takes no time to derive, as the derivation makes no difference here.
const Key& quick_key() {
    static const Key key(Protection::Derivation::Sha256, {"", "password"});

    return key;
}

const IMultiKey& rsa_key() {
    static const auto key = IMultiKey::Rsa(2'048);

    return *key;
}

// What an identity's block opens to.
Json identity() {
    return Json(Json::Object{
        {"private_key", rsa_key().private_pem()},
        {"created", created},
        {"fallback", some_id},
    });
}

Json identity_with(const string& member, const Json& value) {
    auto changed = identity();

    changed[member] = value;
    return changed;
}

Json identity_without(const string& member) {
    auto changed = identity();

    changed.object().erase(member);
    return changed;
}

// Why PersonKey::parse() refuses text, or nothing when it does not.
string refusal(string_view text) {
    try {
        (void)PersonKey::parse(text);
    } catch (const PersonKey::Unusable& error) {
        return error.what();
    }

    return {};
}

testing::AssertionResult refused(const Json& block, const string& reason) {
    const auto given = refusal(block.to_string());

    if (given.find(reason) == string::npos || given.empty()) {
        return testing::AssertionFailure() << "Refused with \"" << given << '"';
    }

    return testing::AssertionSuccess();
}

} // namespace

TEST(PersonKeyTest, BlockThePythonNodeSealedOpens) {
    const auto block = Converter::text_of(Base64::decode(alice_block));
    const Key key(Protection::Derivation::Argon2id, alice);

    // As it is, and as a drop.
    for (const auto& stored : {block, block + '\0' + "42"}) {
        const auto person = PersonKey::open(stored, key);

        EXPECT_EQ(person.id().to_string(), alice_id);
        EXPECT_EQ(person.created(), created);
        EXPECT_EQ(person.fallback(), Identifier::parse(alice_fallback));
        EXPECT_FALSE(person.fallback_for());
    }
}

TEST(PersonKeyTest, PersonIsNamedByTheirPublicKey) {
    const auto person = PersonKey::parse(identity().to_string());

    EXPECT_EQ(person.public_pem(), rsa_key().public_pem());
    EXPECT_EQ(person.id(), Identifier::of(Converter::bytes_of(rsa_key().public_pem())));
}

TEST(PersonKeyTest, KeySignsAndDecrypts) {
    const auto person = PersonKey::parse(identity().to_string());
    const auto signature = person.key().RsaPssSha256()->sign("text");
    const auto ciphertext = rsa_key().RsaOaepSha256()->encrypt("secret", {});

    EXPECT_TRUE(rsa_key().RsaPssSha256()->verify("text", signature));
    EXPECT_EQ(person.key().RsaOaepSha256()->decrypt(ciphertext, {}), "secret");
}

TEST(PersonKeyTest, FallbackNamesTheIdentityItIsFor) {
    auto block = identity_without("fallback");

    block["fallback_for"] = other_id;

    const auto person = PersonKey::parse(block.to_string());

    EXPECT_FALSE(person.fallback());
    EXPECT_EQ(person.fallback_for(), Identifier::parse(other_id));
}

TEST(PersonKeyTest, FallbackThatTookOverNamesBoth) {
    const auto person = PersonKey::parse(identity_with("fallback_for", other_id).to_string());

    EXPECT_EQ(person.fallback(), Identifier::parse(some_id));
    EXPECT_EQ(person.fallback_for(), Identifier::parse(other_id));
}

TEST(PersonKeyTest, NullFallbackIsNone) {
    EXPECT_FALSE(PersonKey::parse(identity_with("fallback_for", nullptr).to_string())
                     .fallback_for());
}

TEST(PersonKeyTest, BlockNamingNoFallbackNorWhatItIsOneForIsRefused) {
    const string reason = R"(must name a "fallback", a "fallback_for", or both)";

    EXPECT_TRUE(refused(identity_without("fallback"), reason));
    EXPECT_TRUE(refused(identity_with("fallback", nullptr), reason));
}

TEST(PersonKeyTest, FallbackThatIsNoIdIsRefused) {
    for (const string member : {"fallback", "fallback_for"}) {
        const auto reason = "\"" + member + "\" must be an id";

        EXPECT_TRUE(refused(identity_with(member, 7), reason));
        EXPECT_TRUE(refused(identity_with(member, "sha256/ABC"), reason));
        EXPECT_TRUE(refused(identity_with(member, "md5/0123456789abcdef0123456789abcdef"),
                            reason));
    }
}

TEST(PersonKeyTest, TimeItWasMadeMustBeOneInUtcToTheSecond) {
    const string reason = R"("created" must be a UTC time to the second)";

    EXPECT_TRUE(refused(identity_without("created"), reason));
    EXPECT_TRUE(refused(identity_with("created", 7), reason));

    for (const auto* const text : {
             "",
             "2026-10-10",
             "2026-10-10T14:03:22",
             "2026-10-10T14:03:22+00:00",
             "2026-10-10T14:03:22.5Z",
             "2026-10-10 14:03:22Z",
             "2026-10-10T14:03:22Z ",
             " 2026-10-10T14:03:22Z",
             "2026-1-5T14:03:22Z",
             "2026-02-29T14:03:22Z",
             "2026-13-10T14:03:22Z",
             "2026-10-10T24:03:22Z",
             "2026-10-10T14:03:60Z",
         }) {
        EXPECT_TRUE(refused(identity_with("created", text), reason)) << text;
    }

    EXPECT_TRUE(refused(identity_with("created", string(created) + '\0'), reason));
    EXPECT_EQ(refusal(identity_with("created", "2028-02-29T23:59:59Z").to_string()), "");
}

TEST(PersonKeyTest, KeyUnder2048BitsIsRefused) {
    const auto small = IMultiKey::Rsa(1'024)->private_pem();

    EXPECT_TRUE(refused(identity_with("private_key", small), "at least 2048 bits, not 1024"));
}

TEST(PersonKeyTest, AnythingButAnRsaPrivateKeyIsRefused) {
    const string reason = R"("private_key" must be an RSA private key)";

    EXPECT_TRUE(refused(identity_without("private_key"), reason));
    EXPECT_TRUE(refused(identity_with("private_key", 7), reason));
    EXPECT_TRUE(refused(identity_with("private_key", "not a key"), reason));
    EXPECT_TRUE(refused(identity_with("private_key", ISignKey::Ed25519()->private_pem()),
                        reason));
    EXPECT_TRUE(refused(identity_with("private_key", rsa_key().public_pem()), reason));
}

TEST(PersonKeyTest, AnythingButAJsonObjectIsRefused) {
    EXPECT_NE(refusal(""), "");
    EXPECT_NE(refusal("not JSON"), "");
    EXPECT_NE(refusal("\xff\xfe"), "");
    EXPECT_TRUE(refused(Json(Json::Array{}), "must be a JSON object"));
}

TEST(PersonKeyTest, RefusalDoesNotGiveThePrivateKey) {
    auto pem = rsa_key().private_pem();
    const auto secret = pem.substr(100, 20);

    pem.resize(pem.size() / 2);

    const auto reason = refusal(identity_with("private_key", pem).to_string());

    EXPECT_NE(reason, "");
    EXPECT_EQ(reason.find(secret), string::npos);
}

TEST(PersonKeyTest, WrongKeyDoesNotOpenABlock) {
    const auto block = quick_key().protect(identity().to_string());

    EXPECT_NO_THROW((void)PersonKey::open(block, quick_key()));
    EXPECT_THROW((void)PersonKey::open(block, Key(Protection::Derivation::Sha256, {"", "other"})),
                 invalid_argument);
}

TEST(PersonKeyTest, WhatIsNotProtectedDoesNotOpen) {
    EXPECT_THROW((void)PersonKey::open(identity().to_string(), quick_key()), invalid_argument);
}

TEST(PersonKeyTest, BlockThatOpensToNoIdentityIsUnusable) {
    EXPECT_THROW((void)PersonKey::open(quick_key().protect("{}"), quick_key()),
                 PersonKey::Unusable);
}

TEST(PersonKeyTest, BlockThatOpensToTooMuchIsNotOpened) {
    const auto large = identity_with("more", string(PersonKey::max_block_bytes, ' '));

    EXPECT_THROW((void)PersonKey::open(quick_key().protect(large.to_string()), quick_key()),
                 invalid_argument);
}
