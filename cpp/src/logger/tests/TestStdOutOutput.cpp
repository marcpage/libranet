#include <gtest/gtest.h>

#include "logger/StdOutOutput.hpp"

using logger::StdOutOutput;
using testing::internal::CaptureStdout;
using testing::internal::GetCapturedStdout;

TEST(StdOutOutputTest, WritesToStdout) {
    StdOutOutput output;

    CaptureStdout();
    output.log("to stdout\n");

    EXPECT_EQ(GetCapturedStdout(), "to stdout\n");
}
