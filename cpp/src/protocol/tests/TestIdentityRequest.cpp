#include <gtest/gtest.h>
#include <chrono>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

#include "protocol/IdentityRequest.hpp"
#include "types/Json.hpp"

using protocol::IdentityRequest;
using std::invalid_argument;
using std::nullopt;
using std::string;
using std::string_view;
using std::chrono::milliseconds;
using types::Json;

namespace {

Json::Object identity_members() {
    return Json::parse(R"({"username": "alice", "password": "correct horse",
                           "fallback_password": "battery staple", "key_bits": 3072,
                           "seconds": 10, "minimum_bits": 16})")
        .object();
}

// What parse() is given, with the member named name as value.
string identity_with(const string& name, const Json& value) {
    auto members = identity_members();

    members[name] = value;
    return Json(members).to_string();
}

string identity_without(const string& name) {
    auto members = identity_members();

    members.erase(name);
    return Json(members).to_string();
}

// Why parse() turns text down, or "" when it does not.
string refusal_of(string_view text) {
    try {
        (void)IdentityRequest::parse(text);
    } catch (const invalid_argument& error) {
        return error.what();
    }

    return "";
}

// As refusal_of(), of parse_takeover().
string takeover_refusal_of(string_view text) {
    try {
        (void)IdentityRequest::parse_takeover(text);
    } catch (const invalid_argument& error) {
        return error.what();
    }

    return "";
}

} // namespace

TEST(IdentityRequestTest, IdentityIsReadFromJson) {
    const auto request = IdentityRequest::parse(Json(identity_members()).to_string());

    EXPECT_EQ(request.username(), "alice");
    EXPECT_EQ(request.password(), "correct horse");
    EXPECT_EQ(request.fallback_password(), "battery staple");
    EXPECT_EQ(request.key_bits(), 3072);
    EXPECT_EQ(request.search_ms(), milliseconds(10'000));
    EXPECT_EQ(request.minimum_bits(), 16);
}

TEST(IdentityRequestTest, TakeoverIsReadWithNoKeyBits) {
    const auto request = IdentityRequest::parse_takeover(identity_without("key_bits"));

    EXPECT_EQ(request.username(), "alice");
    EXPECT_EQ(request.password(), "correct horse");
    EXPECT_EQ(request.fallback_password(), "battery staple");
    EXPECT_EQ(request.key_bits(), nullopt);
    EXPECT_EQ(request.search_ms(), milliseconds(10'000));
    EXPECT_EQ(request.minimum_bits(), 16);
}

TEST(IdentityRequestTest, TakeoverLeavesOutKeyBitsItIsGiven) {
    EXPECT_EQ(IdentityRequest::parse_takeover(identity_with("key_bits", 1024)).key_bits(), nullopt);
}

TEST(IdentityRequestTest, UsernameAndPasswordsAreKeptAsTheyAreGiven) {
    const auto request = IdentityRequest::parse(
        R"({"username": " ALICE ", "password": " passwe\u0301\n", "key_bits": 2048,
            "fallback_password": "e\u0301 staple", "seconds": 0})");

    EXPECT_EQ(request.username(), " ALICE ");
    EXPECT_EQ(request.password(), " passwe\u0301\n");
    EXPECT_EQ(request.fallback_password(), "e\u0301 staple");
}

TEST(IdentityRequestTest, MinimumBitsIsZeroWhenLeftOut) {
    EXPECT_EQ(IdentityRequest::parse(identity_without("minimum_bits")).minimum_bits(), 0);
}

TEST(IdentityRequestTest, SecondsMayBeAFraction) {
    EXPECT_EQ(IdentityRequest::parse(identity_with("seconds", 0.29)).search_ms(),
              milliseconds(290));
}

// Which sizes this node makes, and how long it searches, are its settings'.
TEST(IdentityRequestTest, WhatOnlyASettingLimitsIsTaken) {
    EXPECT_EQ(IdentityRequest::parse(identity_with("key_bits", 2048)).key_bits(), 2048);
    EXPECT_EQ(IdentityRequest::parse(identity_with("key_bits", 2049)).key_bits(), 2049);
    EXPECT_EQ(IdentityRequest::parse(identity_with("key_bits", 65536)).key_bits(), 65536);
    EXPECT_EQ(IdentityRequest::parse(identity_with("minimum_bits", 256)).minimum_bits(), 256);
    EXPECT_EQ(IdentityRequest::parse(identity_with("seconds", 1'000'000'000)).search_ms(),
              milliseconds(1'000'000'000'000));
}

TEST(IdentityRequestTest, MemberOfAnotherTypeIsRefusedWithoutGivingIt) {
    EXPECT_EQ(refusal_of(identity_without("username")), R"("username" must be a string)");
    EXPECT_EQ(refusal_of(identity_with("username", 7)), R"("username" must be a string)");
    EXPECT_EQ(refusal_of(identity_without("password")), R"("password" must be a string)");
    EXPECT_EQ(refusal_of(identity_with("password", 12345678)), R"("password" must be a string)");
    EXPECT_EQ(refusal_of(identity_without("fallback_password")),
              R"("fallback_password" must be a string)");
    EXPECT_EQ(refusal_of(identity_with("fallback_password", nullptr)),
              R"("fallback_password" must be a string)");
}

TEST(IdentityRequestTest, KeyBitsOfNoSizeAPersonMayHaveIsRefused) {
    const string refusal = R"("key_bits" must be a whole number, at least 2048)";

    EXPECT_EQ(refusal_of(identity_without("key_bits")), refusal);
    EXPECT_EQ(refusal_of(identity_with("key_bits", "3072")), refusal);
    EXPECT_EQ(refusal_of(identity_with("key_bits", true)), refusal);
    EXPECT_EQ(refusal_of(identity_with("key_bits", 3072.5)), refusal);
    EXPECT_EQ(refusal_of(identity_with("key_bits", 2047)), refusal);
    EXPECT_EQ(refusal_of(identity_with("key_bits", -3072)), refusal);
}

TEST(IdentityRequestTest, SecondsOutOfRangeIsRefused) {
    const string refusal = R"("seconds" must be a number from 0 to 1000000000)";

    EXPECT_EQ(refusal_of(identity_without("seconds")), refusal);
    EXPECT_EQ(refusal_of(identity_with("seconds", "10")), refusal);
    EXPECT_EQ(refusal_of(identity_with("seconds", nullptr)), refusal);
    EXPECT_EQ(refusal_of(identity_with("seconds", -1)), refusal);
    EXPECT_EQ(refusal_of(identity_with("seconds", -0.0001)), refusal);
    EXPECT_EQ(refusal_of(identity_with("seconds", 1'000'000'000.5)), refusal);
    EXPECT_EQ(refusal_of(identity_with("seconds", 1e300)), refusal);
}

TEST(IdentityRequestTest, MinimumBitsOutOfRangeIsRefused) {
    const string refusal = R"("minimum_bits" must be a whole number from 0 to 256)";

    EXPECT_EQ(refusal_of(identity_with("minimum_bits", "16")), refusal);
    EXPECT_EQ(refusal_of(identity_with("minimum_bits", nullptr)), refusal);
    EXPECT_EQ(refusal_of(identity_with("minimum_bits", 1.5)), refusal);
    EXPECT_EQ(refusal_of(identity_with("minimum_bits", -1)), refusal);
    EXPECT_EQ(refusal_of(identity_with("minimum_bits", 257)), refusal);
}

TEST(IdentityRequestTest, ShortPasswordIsRefused) {
    EXPECT_EQ(refusal_of(identity_with("password", "seven77")),
              R"("password" must be at least 8 characters)");
    EXPECT_EQ(refusal_of(identity_with("password", "")), R"("password" must not be empty)");
    EXPECT_EQ(refusal_of(identity_with("fallback_password", "seven77")),
              R"("fallback_password" must be at least 8 characters)");
    EXPECT_EQ(refusal_of(identity_with("password", "eight888")), "");
}

TEST(IdentityRequestTest, PasswordsLengthIsCountedInNormalizedCharacters) {
    // Seven characters in 14 bytes, then eight.
    EXPECT_NE(refusal_of(identity_with("password", "\u00e9\u00e9\u00e9\u00e9\u00e9\u00e9\u00e9")),
              "");
    EXPECT_EQ(
        refusal_of(identity_with("password", "\u00e9\u00e9\u00e9\u00e9\u00e9\u00e9\u00e9\u00e9")),
        "");
    // Eight as typed, seven once composed.
    EXPECT_NE(refusal_of(identity_with("password", "passwe\u0301")), "");
}

// It opens a fallback made already, which a rule for new ones must not lock
// out.
TEST(IdentityRequestTest, TakeoversOwnPasswordMayBeShort) {
    EXPECT_EQ(IdentityRequest::parse_takeover(identity_with("password", "x")).password(), "x");
    EXPECT_EQ(takeover_refusal_of(identity_with("password", "")),
              R"("password" must not be empty)");
    EXPECT_EQ(takeover_refusal_of(identity_with("fallback_password", "seven77")),
              R"("fallback_password" must be at least 8 characters)");
}

TEST(IdentityRequestTest, PasswordsThatAreTheSameOnceNormalizedAreRefused) {
    const string refusal = R"("fallback_password" must not be the password)";
    auto composed_apart = identity_members();

    composed_apart["password"] = "passwo\u00e9d";
    composed_apart["fallback_password"] = "passwoe\u0301d";

    EXPECT_EQ(refusal_of(identity_with("fallback_password", "correct horse")), refusal);
    EXPECT_EQ(refusal_of(Json(composed_apart).to_string()), refusal);
    EXPECT_EQ(takeover_refusal_of(Json(composed_apart).to_string()), refusal);
}

TEST(IdentityRequestTest, TextThatIsNotAnObjectIsRefused) {
    EXPECT_EQ(refusal_of(R"(["alice"])"), "An identity to make must be a JSON object");
    EXPECT_EQ(refusal_of("null"), "An identity to make must be a JSON object");
    EXPECT_EQ(takeover_refusal_of(R"("alice")"), "A fallback to take over must be a JSON object");
    EXPECT_NE(refusal_of(""), "");
}

TEST(IdentityRequestTest, TextThatIsNotUtf8IsRefused) {
    EXPECT_EQ(refusal_of(identity_with("password", "password\xff")),
              "An identity to make must be text in UTF-8");
    EXPECT_EQ(takeover_refusal_of(identity_with("username", "\xff")),
              "A fallback to take over must be text in UTF-8");
}

TEST(IdentityRequestTest, TextForTheLogLeavesOutThePasswords) {
    const auto text = Json(identity_members()).to_string();

    EXPECT_EQ(string(IdentityRequest::parse(text)), "identity of 3072 bits for alice");
    EXPECT_EQ(string(IdentityRequest::parse_takeover(text)), "fallback to take over for alice");
}
