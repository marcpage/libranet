#include <gtest/gtest.h>
#include <chrono>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

#include "protocol/BackupRequest.hpp"
#include "protocol/LocalPath.hpp"
#include "types/Json.hpp"

using protocol::BackupRequest;
using protocol::LocalPath;
using std::invalid_argument;
using std::nullopt;
using std::string;
using std::string_view;
using std::chrono::minutes;
using types::Json;

namespace {

using Milliseconds = BackupRequest::Milliseconds;

constexpr string_view not_a_request =
    R"(A backup must be a JSON object whose "directory" is a string)";
constexpr string_view not_a_number = R"(A backup's "interval_seconds" must be a number)";
constexpr string_view out_of_range =
    R"(A backup's "interval_seconds" must be from 0.001 to 1000000000)";

// Why BackupRequest::parse() turns text down, or "" when it does not.
string refusal_of(string_view text) {
    try {
        (void)BackupRequest::parse(text);
    } catch (const invalid_argument& error) {
        return error.what();
    }

    return "";
}

// A request for a folder to be looked at every interval, which is JSON.
string every(const string& interval) {
    return R"({"directory": "/home/me", "interval_seconds": )" + interval + "}";
}

} // namespace

TEST(BackupRequestTest, RequestIsReadFromJson) {
    const auto request =
        BackupRequest::parse(R"({"directory": "/home/me/Pictures", "interval_seconds": 900})");

    EXPECT_EQ(request.directory().to_string(), "/home/me/Pictures");
    EXPECT_EQ(request.interval_ms(), Milliseconds(900'000));
}

TEST(BackupRequestTest, TextThatIsNotUtf8IsRefused) {
    EXPECT_EQ(refusal_of("{\"directory\": \"/home/\xff\"}"), "A backup must be text in UTF-8");
}

TEST(BackupRequestTest, IntervalMayBeLeftOut) {
    EXPECT_EQ(BackupRequest::parse(R"({"directory": "/home/me"})").interval_ms(), nullopt);
    EXPECT_EQ(BackupRequest::parse(every("null")).interval_ms(), nullopt);
}

TEST(BackupRequestTest, IntervalIsReadToTheMillisecond) {
    EXPECT_EQ(BackupRequest::parse(every("1.5")).interval_ms(), Milliseconds(1'500));
    EXPECT_EQ(BackupRequest::parse(every("0.0014")).interval_ms(), Milliseconds(1));
    EXPECT_EQ(BackupRequest::parse(every("0.0016")).interval_ms(), Milliseconds(2));
}

TEST(BackupRequestTest, OtherMembersAreLeftOut) {
    const auto request = BackupRequest::parse(R"({"job_id": "abc", "directory": "/home/me"})");

    EXPECT_EQ(request.job_id(), LocalPath::request_id({"/home/me"}));
}

// A known answer, from the Python node's identifier().
TEST(BackupRequestTest, JobIdIsThePythonNodes) {
    EXPECT_EQ(BackupRequest(LocalPath::parse("/home/me/Pictures")).job_id(), "7a85694611102783");
}

TEST(BackupRequestTest, FolderAloneDecidesTheJobId) {
    const auto folder = LocalPath::parse("/home/me");
    const auto job_id = BackupRequest(folder).job_id();

    EXPECT_EQ(BackupRequest(folder, Milliseconds(1)).job_id(), job_id);
    EXPECT_EQ(BackupRequest::parse(R"({"directory": "/home/./me/"})").job_id(), job_id);
    EXPECT_NE(BackupRequest(LocalPath::parse("/home/you")).job_id(), job_id);
}

TEST(BackupRequestTest, RequestThatIsNotAnObjectWithAStringDirectoryIsRefused) {
    EXPECT_EQ(refusal_of("{}"), not_a_request);
    EXPECT_EQ(refusal_of(R"({"directory": 7})"), not_a_request);
    EXPECT_EQ(refusal_of(R"({"directory": null})"), not_a_request);
    EXPECT_EQ(refusal_of(R"(["/home/me"])"), not_a_request);
    EXPECT_EQ(refusal_of(R"("/home/me")"), not_a_request);
    EXPECT_FALSE(refusal_of("/home/me").empty());
    EXPECT_FALSE(refusal_of("").empty());
}

TEST(BackupRequestTest, DirectoryThatIsNotALocalPathIsRefused) {
    EXPECT_EQ(refusal_of(R"({"directory": "Pictures"})"),
              "A local path must be absolute: Pictures");
    EXPECT_FALSE(refusal_of(R"({"directory": "/home/me/../root"})").empty());
    EXPECT_FALSE(refusal_of(R"({"directory": "/home/\u0000me"})").empty());
}

TEST(BackupRequestTest, IntervalThatIsNotANumberIsRefused) {
    for (const auto* const interval : {R"("hourly")", R"("900")", "true", "[900]", "{}"}) {
        EXPECT_EQ(refusal_of(every(interval)), not_a_number) << interval;
    }
}

TEST(BackupRequestTest, IntervalOutOfRangeIsRefused) {
    for (const auto* const interval :
         {"0", "-1", "0.0004", "1000000000.001", "1000000001", "1e300", "-1e300"}) {
        EXPECT_EQ(refusal_of(every(interval)), out_of_range) << interval;
    }

    EXPECT_EQ(refusal_of(every("0.001")), "");
    EXPECT_EQ(refusal_of(every("1000000000")), "");
}

TEST(BackupRequestTest, IntervalOutOfRangeIsRefusedHoweverItIsGiven) {
    const auto folder = LocalPath::parse("/home/me");
    const auto too_long_ms = BackupRequest::max_interval_ms + Milliseconds(1);

    EXPECT_THROW(BackupRequest(folder, Milliseconds(0)), invalid_argument);
    EXPECT_THROW(BackupRequest(folder, Milliseconds(-1)), invalid_argument);
    EXPECT_THROW(BackupRequest(folder, too_long_ms), invalid_argument);
    EXPECT_NO_THROW(BackupRequest(folder, BackupRequest::max_interval_ms));
}

TEST(BackupRequestTest, RequestIsReadFromJsonAlreadyParsed) {
    const BackupRequest request(LocalPath::parse("/home/me"), minutes(15));
    const auto read = BackupRequest::from_json(request.to_json());

    EXPECT_EQ(read.to_string(), request.to_string());
    EXPECT_THROW((void)BackupRequest::from_json(Json("/home/me")), invalid_argument);
}

// As the Python node's payload() gives each member.
TEST(BackupRequestTest, RequestIsWrittenWithItsJobId) {
    const auto folder = LocalPath::parse("/home/me/Pictures/");

    EXPECT_EQ(BackupRequest(folder, minutes(15)).to_string(),
              R"({"directory":"/home/me/Pictures","interval_seconds":900.0,)"
              R"("job_id":"7a85694611102783"})");
    EXPECT_EQ(BackupRequest(folder).to_string(),
              R"({"directory":"/home/me/Pictures","interval_seconds":null,)"
              R"("job_id":"7a85694611102783"})");
}

TEST(BackupRequestTest, NameIsTheEvents) {
    EXPECT_EQ(string(BackupRequest::name), "backup.job_configured");
}

TEST(BackupRequestTest, TextSaysWhatIsAskedFor) {
    const auto folder = LocalPath::parse("/home/me/Pictures");

    EXPECT_EQ(string(BackupRequest(folder)), "backup job 7a85694611102783 of /home/me/Pictures");
    EXPECT_EQ(string(BackupRequest(folder, minutes(15))),
              "backup job 7a85694611102783 of /home/me/Pictures, every 900000 ms");
}

TEST(BackupRequestTest, WrittenRequestIsReadBackAsItWas) {
    const auto folder = LocalPath::parse("/home/me/Am\u00e9lie \"2\"");

    const auto long_ms = BackupRequest::max_interval_ms - Milliseconds(1);

    for (const auto interval_ms : {Milliseconds(1), Milliseconds(1'234'567), long_ms}) {
        const auto read = BackupRequest::parse(BackupRequest(folder, interval_ms).to_string());

        EXPECT_EQ(read.directory().to_string(), folder.to_string());
        EXPECT_EQ(read.interval_ms(), interval_ms);
    }
}
