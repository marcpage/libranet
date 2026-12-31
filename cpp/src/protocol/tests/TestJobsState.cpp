#include <gtest/gtest.h>
#include <string>

#include "protocol/JobsState.hpp"
#include "types/Json.hpp"

using protocol::JobsState;
using std::string;
using types::Json;

TEST(JobsStateTest, NameIsTheEvents) {
    EXPECT_EQ(string(JobsState::name), "backup.jobs_state");
}

// Not what each job is, which names folders.
TEST(JobsStateTest, TextSaysHowMany) {
    EXPECT_EQ(string(JobsState{}), "0 jobs");
    EXPECT_EQ(string(JobsState{Json::parse(R"([{"directory": "/home/me"}, {}])").array()}),
              "2 jobs");
}

TEST(JobsStateTest, TextOfAnErrorIsTheError) {
    EXPECT_EQ(string(JobsState{{}, "no jobs here"}), "error: no jobs here");
}
