#include <gtest/gtest.h>
#include <string>

#include "protocol/RunRequested.hpp"

using protocol::RunRequested;
using std::string;

TEST(RunRequestedTest, NameIsTheEvents) {
    EXPECT_EQ(string(RunRequested::name), "backup.run_requested");
}

TEST(RunRequestedTest, TextNamesTheJob) {
    EXPECT_EQ(string(RunRequested{"7a85694611102783"}), "run of backup job 7a85694611102783");
}
