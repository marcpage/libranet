#include <gtest/gtest.h>

#include "logger/StdErrOutput.hpp"

using logger::StdErrOutput;
using testing::internal::CaptureStderr;
using testing::internal::GetCapturedStderr;

TEST(StdErrOutputTest, WritesToStderr) {
    StdErrOutput output;

    CaptureStderr();
    output.log("to stderr\n");

    EXPECT_EQ(GetCapturedStderr(), "to stderr\n");
}
