#include <gtest/gtest.h>
#include <stdexcept>
#include <string>
#include <string_view>

#include "protocol/Credentials.hpp"

using protocol::Credentials;
using std::invalid_argument;
using std::string;
using std::string_view;

namespace {

// Why Credentials::parse() turns text down, or "" when it does not.
string refusal_of(string_view text) {
    try {
        (void)Credentials::parse(text);
    } catch (const invalid_argument& error) {
        return error.what();
    }

    return "";
}

} // namespace

TEST(CredentialsTest, CredentialsAreReadFromJson) {
    const auto credentials =
        Credentials::parse(R"({"username": "alice", "password": "correct horse"})");

    EXPECT_EQ(credentials.username(), "alice");
    EXPECT_EQ(credentials.password(), "correct horse");
}

TEST(CredentialsTest, UsernameAndPasswordAreKeptAsTheyAreGiven) {
    const auto credentials =
        Credentials::parse(R"({"username": " ALICE\u00e9 ", "password": " e\u0301\n "})");

    EXPECT_EQ(credentials.username(), " ALICE\u00e9 ");
    EXPECT_EQ(credentials.password(), " e\u0301\n ");
}

// Only a new identity's password must be 8 characters.
TEST(CredentialsTest, ShortPasswordIsTaken) {
    EXPECT_EQ(Credentials::parse(R"({"username": "alice", "password": "x"})").password(), "x");
}

TEST(CredentialsTest, OtherMembersAreLeftOut) {
    const auto credentials =
        Credentials::parse(R"({"username": "alice", "password": "correct horse", "seconds": 7})");

    EXPECT_EQ(credentials.username(), "alice");
}

TEST(CredentialsTest, TextThatIsNotAnObjectWithBothStringsIsRefused) {
    const string not_credentials =
        R"(Credentials must be a JSON object whose "username" and "password" are strings)";

    EXPECT_EQ(refusal_of("{}"), not_credentials);
    EXPECT_EQ(refusal_of(R"({"username": "alice"})"), not_credentials);
    EXPECT_EQ(refusal_of(R"({"password": "secret"})"), not_credentials);
    EXPECT_EQ(refusal_of(R"({"username": 7, "password": "secret"})"), not_credentials);
    EXPECT_EQ(refusal_of(R"({"username": null, "password": "secret"})"), not_credentials);
    EXPECT_EQ(refusal_of(R"({"username": "alice", "password": 12345678})"), not_credentials);
    EXPECT_EQ(refusal_of(R"({"username": "alice", "password": null})"), not_credentials);
    EXPECT_EQ(refusal_of(R"(["alice", "secret"])"), not_credentials);
    EXPECT_EQ(refusal_of(R"("alice")"), not_credentials);
}

TEST(CredentialsTest, TextThatIsNotJsonIsRefusedWithoutGivingThePassword) {
    const auto refusal = refusal_of(R"({"username": "alice", "password": "secret")");

    EXPECT_FALSE(refusal.empty());
    EXPECT_EQ(refusal.find("secret"), string::npos);
    EXPECT_FALSE(refusal_of("").empty());
}

TEST(CredentialsTest, EmptyPasswordIsRefused) {
    EXPECT_EQ(refusal_of(R"({"username": "alice", "password": ""})"),
              "A password must not be empty");
    EXPECT_THROW((void)Credentials("alice", ""), invalid_argument);
}

TEST(CredentialsTest, TextThatIsNotUtf8IsRefused) {
    const string not_utf8 = "Credentials must be text in UTF-8";

    EXPECT_EQ(refusal_of("{\"username\": \"\xff\", \"password\": \"secret\"}"), not_utf8);
    EXPECT_EQ(refusal_of("{\"username\": \"alice\", \"password\": \"\xff\"}"), not_utf8);
}

TEST(CredentialsTest, TextForTheLogLeavesOutThePassword) {
    EXPECT_EQ(string(Credentials("alice", "correct horse")), "credentials of alice");
}
