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
    EXPECT_EQ(string(TasksState{}), "0 builds, 0 exports, 0 restores");
    EXPECT_EQ(string(TasksState{Json::parse(R"([{"directory": "/home/me"}, {}])").array(),
                                Json::parse(R"([{"archive": "/home/me/site.zip"}])").array(),
                                Json::parse(R"([{}, {}, {}])").array()}),
              "2 builds, 1 exports, 3 restores");
}

TEST(TasksStateTest, TextOfAnErrorIsTheError) {
    EXPECT_EQ(string(TasksState{{}, {}, {}, "no builds here"}), "error: no builds here");
}
