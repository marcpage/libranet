#include <gtest/gtest.h>
#include <string>

#include "protocol/JobRemoved.hpp"

using protocol::JobRemoved;
using std::string;

TEST(JobRemovedTest, NameIsTheEvents) {
    EXPECT_EQ(string(JobRemoved::name), "backup.job_removed");
}

TEST(JobRemovedTest, TextNamesTheJob) {
    EXPECT_EQ(string(JobRemoved{"7a85694611102783"}), "removal of backup job 7a85694611102783");
}
