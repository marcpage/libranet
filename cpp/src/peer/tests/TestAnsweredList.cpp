#include <gtest/gtest.h>
#include <optional>
#include <string>

#include "http/Response.hpp"
#include "http/ResponseCode.hpp"
#include "peer/AnsweredList.hpp"
#include "protocol/SeekList.hpp"
#include "types/Constants.hpp"

using http::Response;
using http::ResponseCode;
using peer::AnsweredList;
using protocol::SeekList;
using std::optional;
using std::string;
using types::max_decompressed_list_size;

namespace {

constexpr auto seek_list_text = R"({"data":[],"search":["2cf2"]})";

// The seek list an answer with status and body holds.
optional<SeekList> read(ResponseCode::Status status, const string& body) {
    Response answer;

    answer.set_status_code(status);
    answer.set_body(body);
    return AnsweredList::read<SeekList>(answer, max_decompressed_list_size, "seek list", "a node");
}

} // namespace

TEST(AnsweredListTest, ListIsRead) {
    const auto list = read(ResponseCode::Status::Ok, seek_list_text);

    EXPECT_EQ(list.value_or(SeekList()).search().size(), 1);
}

TEST(AnsweredListTest, AnswerOtherThanOkHoldsNone) {
    EXPECT_FALSE(read(ResponseCode::Status::NotFound, seek_list_text).has_value());
    EXPECT_FALSE(read(ResponseCode::Status::Accepted, seek_list_text).has_value());
}

TEST(AnsweredListTest, BodyThatIsNoListHoldsNone) {
    EXPECT_FALSE(read(ResponseCode::Status::Ok, "[]").has_value());
    EXPECT_FALSE(read(ResponseCode::Status::Ok, "").has_value());
}
