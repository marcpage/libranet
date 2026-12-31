#include <gtest/gtest.h>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

#include "protocol/BuildRequest.hpp"
#include "protocol/LocalPath.hpp"

using protocol::BuildRequest;
using protocol::LocalPath;
using std::invalid_argument;
using std::nullopt;
using std::string;
using std::string_view;

namespace {

// Why BuildRequest::parse() turns text down, or "" when it does not.
string refusal_of(string_view text) {
    try {
        (void)BuildRequest::parse(text);
    } catch (const invalid_argument& error) {
        return error.what();
    }

    return "";
}

} // namespace

TEST(BuildRequestTest, RequestIsReadFromJson) {
    const auto request =
        BuildRequest::parse(R"({"directory": "/home/me/Pictures", "password": "correct horse"})");

    EXPECT_EQ(request.directory().to_string(), "/home/me/Pictures");
    EXPECT_EQ(request.password(), "correct horse");
}

TEST(BuildRequestTest, PasswordMayBeLeftOut) {
    EXPECT_EQ(BuildRequest::parse(R"({"directory": "/site"})").password(), nullopt);
    EXPECT_EQ(BuildRequest::parse(R"({"directory": "/site", "password": null})").password(),
              nullopt);
}

TEST(BuildRequestTest, PasswordIsKeptAsItIsGiven) {
    const auto request = BuildRequest::parse(R"({"directory": "/site", "password": " \u00e9\n "})");

    EXPECT_EQ(request.password(), " \u00e9\n ");
}

TEST(BuildRequestTest, DirectoryIsNormalized) {
    const auto request = BuildRequest::parse(R"({"directory": "/home//me/./Pictures/"})");

    EXPECT_EQ(request.directory().to_string(), "/home/me/Pictures");
}

TEST(BuildRequestTest, OtherMembersAreLeftOut) {
    const auto request = BuildRequest::parse(R"({"directory": "/site", "build_id": 7})");

    EXPECT_EQ(request.directory().to_string(), "/site");
}

// A known answer, from the Python node's BuildRequest.
TEST(BuildRequestTest, BuildIdIsThePythonNodes) {
    EXPECT_EQ(BuildRequest::parse(R"({"directory": "/home/me/Pictures/"})").build_id(),
              "7a85694611102783");
}

TEST(BuildRequestTest, BuildIdIsTheSameWithAPassword) {
    const auto directory = LocalPath::parse("/home/me/Pictures");

    EXPECT_EQ(BuildRequest(directory, "correct horse").build_id(), "7a85694611102783");
}

TEST(BuildRequestTest, RequestThatIsNotAnObjectWithAStringDirectoryIsRefused) {
    const string not_a_request = R"(A build must be a JSON object whose "directory" is a string)";

    EXPECT_EQ(refusal_of("{}"), not_a_request);
    EXPECT_EQ(refusal_of(R"({"directory": 7})"), not_a_request);
    EXPECT_EQ(refusal_of(R"({"directory": null})"), not_a_request);
    EXPECT_EQ(refusal_of(R"(["/site"])"), not_a_request);
    EXPECT_EQ(refusal_of(R"("/site")"), not_a_request);
    EXPECT_FALSE(refusal_of("/site").empty());
    EXPECT_FALSE(refusal_of("").empty());
}

TEST(BuildRequestTest, DirectoryThatIsNotALocalPathIsRefused) {
    EXPECT_EQ(refusal_of(R"({"directory": "site"})"), "A local path must be absolute: site");
    EXPECT_FALSE(refusal_of(R"({"directory": "/home/../site"})").empty());
    EXPECT_FALSE(refusal_of(R"({"directory": "/si\u0000te"})").empty());
}

TEST(BuildRequestTest, RootIsRefused) {
    const string root = "A directory to build must not be the root, which has nothing beside it";

    EXPECT_EQ(refusal_of(R"({"directory": "/"})"), root);
    EXPECT_EQ(refusal_of(R"({"directory": "//."})"), root);
    EXPECT_THROW(BuildRequest(LocalPath::parse("/")), invalid_argument);
}

TEST(BuildRequestTest, EmptyPasswordIsRefused) {
    EXPECT_EQ(refusal_of(R"({"directory": "/site", "password": ""})"),
              "A password must not be empty; leave it out for none");
    EXPECT_THROW(BuildRequest(LocalPath::parse("/site"), ""), invalid_argument);
}

TEST(BuildRequestTest, PasswordThatIsNotAStringIsRefusedWithoutGivingIt) {
    const string not_a_string = R"(A build's "password" must be a string)";

    EXPECT_EQ(refusal_of(R"({"directory": "/site", "password": 12345678})"), not_a_string);
    EXPECT_EQ(refusal_of(R"({"directory": "/site", "password": ["secret"]})"), not_a_string);
    EXPECT_EQ(refusal_of(R"({"directory": "/site", "password": false})"), not_a_string);
}

TEST(BuildRequestTest, RequestThatIsNotUtf8IsRefused) {
    const string not_utf8 = "A build must be text in UTF-8";

    EXPECT_EQ(refusal_of("{\"directory\": \"/\xff\"}"), not_utf8);
    EXPECT_EQ(refusal_of("{\"directory\": \"/site\", \"password\": \"\xff\"}"), not_utf8);
}

TEST(BuildRequestTest, TextSaysOnlyWhetherThereIsAPassword) {
    const auto directory = LocalPath::parse("/home/me/Pictures");

    EXPECT_EQ(string(BuildRequest(directory)), "build 7a85694611102783 of /home/me/Pictures");
    EXPECT_EQ(string(BuildRequest(directory, "correct horse")),
              "build 7a85694611102783 of /home/me/Pictures, with a password");
}
