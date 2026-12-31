#include <gtest/gtest.h>
#include <stdexcept>
#include <string>
#include <string_view>

#include "protocol/ExportRequest.hpp"
#include "protocol/OnConflict.hpp"
#include "types/Json.hpp"

using protocol::ExportRequest;
using protocol::OnConflict;
using std::invalid_argument;
using std::string;
using std::string_view;
using types::Json;

namespace {

// The SHA-256 of nothing (FIPS 180-2), as a bundle's id.
constexpr auto bundle_id =
    "sha256/e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855";
constexpr auto archive_path = "/home/me/site.zip";

// A request to export the bundle to the archive, with value as its member
// named key: another member, or another value for one it has.
Json request_with(const string& key, const Json& value) {
    Json request(Json::Object{{"bundle", bundle_id}, {"archive", archive_path}});

    request[key] = value;
    return request;
}

ExportRequest parsed(const Json& request) {
    return ExportRequest::parse(request.to_string());
}

// A request with only what one must have.
ExportRequest plain_request() {
    return parsed(request_with("archive", archive_path));
}

// Why ExportRequest::parse() turns text down, or "" when it does not.
string refusal_of(string_view text) {
    try {
        (void)ExportRequest::parse(text);
    } catch (const invalid_argument& error) {
        return error.what();
    }

    return "";
}

// Why the request request_with() gives is turned down, or "" when it is not.
string refusal_with(const string& key, const Json& value) {
    return refusal_of(request_with(key, value).to_string());
}

} // namespace

TEST(ExportRequestTest, RequestIsReadFromJson) {
    auto json = request_with("on_conflict", "overwrite");

    json["password"] = "correct horse";

    const auto request = parsed(json);

    EXPECT_EQ(request.bundle().to_string(), bundle_id);
    EXPECT_EQ(request.archive().to_string(), archive_path);
    EXPECT_EQ(request.on_conflict(), OnConflict::Behavior::Overwrite);
    EXPECT_EQ(request.password(), "correct horse");
}

TEST(ExportRequestTest, FileInTheWayIsKeptUnlessAskedOtherwise) {
    EXPECT_EQ(plain_request().on_conflict(), OnConflict::Behavior::Refuse);
}

TEST(ExportRequestTest, PasswordMayBeLeftOut) {
    EXPECT_FALSE(plain_request().password());
    EXPECT_FALSE(parsed(request_with("password", nullptr)).password());
}

TEST(ExportRequestTest, ArchiveIsNormalized) {
    EXPECT_EQ(parsed(request_with("archive", "/home//me/./site.zip")).archive().to_string(),
              archive_path);
}

// Known answers, from the Python node's identifier().
TEST(ExportRequestTest, ExportIdIsThePythonNodes) {
    EXPECT_EQ(plain_request().export_id(), "6193a32012732ba3");
    EXPECT_EQ(parsed(request_with("archive", "/tmp/site.zip")).export_id(), "af626c2bf9a842f3");
}

TEST(ExportRequestTest, ExportIdIsOfTheBundleAndArchiveAlone) {
    const auto export_id = plain_request().export_id();

    EXPECT_EQ(parsed(request_with("on_conflict", "overwrite")).export_id(), export_id);
    EXPECT_EQ(parsed(request_with("password", "correct horse")).export_id(), export_id);
    EXPECT_EQ(parsed(request_with("archive", "/home/me//site.zip")).export_id(), export_id);
}

TEST(ExportRequestTest, RequestWithoutABundleAndArchiveIsRefused) {
    const string not_a_request =
        R"(An export must be a JSON object whose "bundle" and "archive" are strings)";

    EXPECT_EQ(refusal_of("[]"), not_a_request);
    EXPECT_EQ(refusal_of("{}"), not_a_request);
    EXPECT_EQ(refusal_of(R"({"archive": "/home/me/site.zip"})"), not_a_request);
    EXPECT_EQ(refusal_with("bundle", nullptr), not_a_request);
    EXPECT_EQ(refusal_with("archive", 1), not_a_request);
    EXPECT_FALSE(refusal_of("").empty());
}

TEST(ExportRequestTest, BundleThatIsNotAnIdentifierIsRefused) {
    EXPECT_FALSE(refusal_with("bundle", "not-a-content-id").empty());
    EXPECT_FALSE(refusal_with("bundle", "sha999/abcd").empty());
}

TEST(ExportRequestTest, ArchiveThatCannotBeAFileIsRefused) {
    const string root = "An export's \"archive\" must not be the root";

    EXPECT_EQ(refusal_with("archive", "/"), root);
    EXPECT_EQ(refusal_with("archive", "//./"), root);
    EXPECT_FALSE(refusal_with("archive", "site.zip").empty());
    EXPECT_FALSE(refusal_with("archive", "/home/../site.zip").empty());
}

TEST(ExportRequestTest, OtherConflictBehaviorIsRefused) {
    EXPECT_FALSE(refusal_with("on_conflict", "merge").empty());
}

TEST(ExportRequestTest, UnusablePasswordIsRefused) {
    EXPECT_EQ(refusal_with("password", Json(Json::Array{"pw"})),
              "An export's \"password\" must be a string");
    EXPECT_EQ(refusal_with("password", ""),
              "A password must not be empty; leave it out for none");
}

// The archive is reported, and the password opens the bundle, in UTF-8.
TEST(ExportRequestTest, RequestThatIsNotUtf8IsRefused) {
    EXPECT_EQ(refusal_with("password", "\xff"), "An export must be text in UTF-8");
    EXPECT_EQ(refusal_with("archive", "/home/\xff.zip"), "An export must be text in UTF-8");
}

TEST(ExportRequestTest, TextSaysWhatIsAskedForButNotThePassword) {
    const string start = "export 6193a32012732ba3 of " + string(bundle_id) + " to " + archive_path;
    auto json = request_with("password", "hunter2");

    json["on_conflict"] = "overwrite";

    EXPECT_EQ(string(plain_request()), start);
    EXPECT_EQ(string(parsed(json)), start + ", overwriting, with a password");
}
