#include <gtest/gtest.h>
#include <stdexcept>
#include <string>

#include "protocol/OnConflict.hpp"
#include "types/Json.hpp"

using protocol::OnConflict;
using std::invalid_argument;
using std::string;
using types::Json;

namespace {

// What a request whose "on_conflict" is value says to do.
OnConflict::Behavior behavior_of(const Json& value) {
    return OnConflict::behavior_in(Json(Json::Object{{"on_conflict", value}}));
}

// Why value is turned down, or "" when it is not.
string refusal_of(const Json& value) {
    try {
        (void)behavior_of(value);
    } catch (const invalid_argument& error) {
        return error.what();
    }

    return "";
}

} // namespace

TEST(OnConflictTest, BehaviorIsReadFromJson) {
    EXPECT_EQ(behavior_of("refuse"), OnConflict::Behavior::Refuse);
    EXPECT_EQ(behavior_of("overwrite"), OnConflict::Behavior::Overwrite);
}

TEST(OnConflictTest, RequestThatDoesNotSayRefuses) {
    EXPECT_EQ(OnConflict::behavior_in(Json(Json::Object{})), OnConflict::Behavior::Refuse);
}

TEST(OnConflictTest, AnythingElseIsRefused) {
    const string not_a_behavior = R"("on_conflict" must be "refuse" or "overwrite")";

    EXPECT_EQ(refusal_of("merge"), not_a_behavior);
    EXPECT_EQ(refusal_of("Overwrite"), not_a_behavior);
    EXPECT_EQ(refusal_of(true), not_a_behavior);
    EXPECT_EQ(refusal_of(nullptr), not_a_behavior);
}

TEST(OnConflictTest, TextIsWhatARequestSays) {
    EXPECT_EQ(OnConflict::to_string(OnConflict::Behavior::Refuse), "refuse");
    EXPECT_EQ(OnConflict::to_string(OnConflict::Behavior::Overwrite), "overwrite");
}
