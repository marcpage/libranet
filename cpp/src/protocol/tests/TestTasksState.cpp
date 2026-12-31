#include <gtest/gtest.h>
#include <string>

#include "protocol/TasksState.hpp"
#include "types/Json.hpp"

using protocol::TasksState;
using std::string;
using types::Json;

TEST(TasksStateTest, NameIsTheEvents) {
    EXPECT_EQ(string(TasksState::name), "backup.tasks_state");
}

// Not what each build is, which names folders.
TEST(TasksStateTest, TextSaysHowMany) {
    EXPECT_EQ(string(TasksState{}), "0 builds");
    EXPECT_EQ(string(TasksState{Json::parse(R"([{"directory": "/home/me"}, {}])").array()}),
              "2 builds");
}

TEST(TasksStateTest, TextOfAnErrorIsTheError) {
    EXPECT_EQ(string(TasksState{{}, "no builds here"}), "error: no builds here");
}
