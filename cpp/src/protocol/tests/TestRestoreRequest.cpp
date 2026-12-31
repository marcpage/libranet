#include <gtest/gtest.h>
#include <stdexcept>
#include <string>
#include <string_view>

#include "protocol/OnConflict.hpp"
#include "protocol/RestoreRequest.hpp"
#include "types/Json.hpp"

using protocol::OnConflict;
using protocol::RestoreRequest;
using std::invalid_argument;
using std::string;
using std::string_view;
using types::Json;

namespace {

// The SHA-256 of nothing (FIPS 180-2), and of "abc", as bundles' ids.
constexpr auto bundle_id =
    "sha256/e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855";
constexpr auto other_bundle_id =
    "sha256/ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
constexpr auto pictures = "/home/me/Pictures";

// The JSON of a request to restore bundle into directory.
string restore_of(const string& bundle, const string& directory) {
    return Json(Json::Object{{"bundle", bundle}, {"directory", directory}}).to_string();
}

// The JSON of a request whose "on_conflict" is on_conflict.
string restore_with(const Json& on_conflict) {
    return Json(Json::Object{
                    {"bundle", bundle_id},
                    {"directory", pictures},
                    {"on_conflict", on_conflict},
                })
        .to_string();
}

string restore_id_of(const string& bundle, const string& directory) {
    return RestoreRequest::parse(restore_of(bundle, directory)).restore_id();
}

// Why RestoreRequest::parse() turns text down, or "" when it does not.
string refusal_of(string_view text) {
    try {
        (void)RestoreRequest::parse(text);
    } catch (const invalid_argument& error) {
        return error.what();
    }

    return "";
}

} // namespace

TEST(RestoreRequestTest, RequestIsReadFromJson) {
    const auto request = RestoreRequest::parse(restore_with("overwrite"));

    EXPECT_EQ(request.bundle().to_string(), bundle_id);
    EXPECT_EQ(request.directory().to_string(), pictures);
    EXPECT_EQ(request.on_conflict(), OnConflict::Behavior::Overwrite);
}

TEST(RestoreRequestTest, ConflictIsRefusedUnlessAskedOtherwise) {
    const auto left_out = RestoreRequest::parse(restore_of(bundle_id, pictures));
    const auto refused = RestoreRequest::parse(restore_with("refuse"));

    EXPECT_EQ(left_out.on_conflict(), OnConflict::Behavior::Refuse);
    EXPECT_EQ(refused.on_conflict(), OnConflict::Behavior::Refuse);
}

TEST(RestoreRequestTest, DirectoryIsNormalized) {
    const auto request = RestoreRequest::parse(restore_of(bundle_id, "/home//me/./Pictures/"));

    EXPECT_EQ(request.directory().to_string(), pictures);
}

// A known answer, from the Python node's identifier().
TEST(RestoreRequestTest, RestoreIdIsThePythonNodes) {
    EXPECT_EQ(restore_id_of(bundle_id, pictures), "664688173882dc8c");
}

TEST(RestoreRequestTest, BundleAndDirectoryAloneDecideTheRestoreId) {
    const auto restore_id = restore_id_of(bundle_id, pictures);

    EXPECT_EQ(restore_id_of(bundle_id, "/home/me//Pictures/"), restore_id);
    EXPECT_EQ(RestoreRequest::parse(restore_with("overwrite")).restore_id(), restore_id);
    EXPECT_NE(restore_id_of(bundle_id, "/home/me/Music"), restore_id);
    EXPECT_NE(restore_id_of(other_bundle_id, pictures), restore_id);
}

TEST(RestoreRequestTest, RequestWithoutABundleAndADirectoryIsRefused) {
    const string not_a_request =
        R"(A restore must be a JSON object whose "bundle" and "directory" are strings)";

    for (const auto* const text :
         {
             "[]",
             "{}",
             "7",
             R"({"bundle": "sha256/abc"})",
             R"({"directory": "/home/me"})",
             R"({"bundle": 7, "directory": "/home/me"})",
             R"({"bundle": "sha256/abc", "directory": null})",
         }) {
        EXPECT_EQ(refusal_of(text), not_a_request) << text;
    }

    EXPECT_FALSE(refusal_of("not JSON").empty());
}

TEST(RestoreRequestTest, RequestTheNodeCannotActOnIsRefused) {
    EXPECT_NE(refusal_of(restore_of("not-an-id", pictures)).find("identifier"), string::npos);
    EXPECT_NE(refusal_of(restore_of("sha999/abcd", pictures)).find("algorithm"), string::npos);
    EXPECT_NE(refusal_of(restore_of(bundle_id, "Pictures")).find("absolute"), string::npos);
    EXPECT_NE(refusal_of(restore_with("merge")).find("on_conflict"), string::npos);
    EXPECT_NE(refusal_of(restore_with(7)).find("on_conflict"), string::npos);
}

// The directory is reported in UTF-8.
TEST(RestoreRequestTest, RequestThatIsNotUtf8IsRefused) {
    EXPECT_EQ(refusal_of(restore_of(bundle_id, "/home/\xff")), "A restore must be text in UTF-8");
}

TEST(RestoreRequestTest, SaysWhatIsRestoredWhere) {
    const auto plain = "restore 664688173882dc8c of " + string(bundle_id) + " into " + pictures;

    EXPECT_EQ(string(RestoreRequest::parse(restore_of(bundle_id, pictures))), plain);
    EXPECT_EQ(string(RestoreRequest::parse(restore_with("overwrite"))), plain + ", overwriting");
    EXPECT_EQ(string(RestoreRequest::name), "backup.restore_requested");
}
