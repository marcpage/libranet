#include <gtest/gtest.h>
#include <cerrno>
#include <string>
#include <system_error>

#include <fcntl.h>
#include <unistd.h>

#include "io/Descriptor.hpp"

using io::Descriptor;
using std::string;
using std::system_error;

namespace {

int opened() {
    // open() takes the mode of a file it makes as C's variable arguments.
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg)
    const auto value = ::open("/dev/null", O_RDONLY | O_CLOEXEC);

    EXPECT_GE(value, 0);
    return value;
}

bool is_open(int value) {
    // fcntl() takes what some commands need as C's variable arguments.
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg)
    return ::fcntl(value, F_GETFD) >= 0;
}

} // namespace

TEST(DescriptorTest, WhatIsOpenIsClosedWhenItIsDestroyed) {
    const auto value = opened();

    {
        const Descriptor descriptor(value);

        EXPECT_TRUE(descriptor.is_open());
        EXPECT_EQ(descriptor.value(), value);
        EXPECT_TRUE(is_open(value));
    }

    EXPECT_FALSE(is_open(value));
}

TEST(DescriptorTest, NothingOpenedIsNotOpen) {
    EXPECT_FALSE(Descriptor(-1).is_open());
}

TEST(DescriptorTest, WhatIsReleasedIsLeftOpen) {
    const auto value = opened();

    {
        Descriptor descriptor(value);

        descriptor.release();
        EXPECT_FALSE(descriptor.is_open());
    }

    EXPECT_TRUE(is_open(value));
    (void)::close(value);
}

TEST(DescriptorTest, CloseClosesItAtOnce) {
    const auto value = opened();
    Descriptor descriptor(value);

    descriptor.close("the file");

    EXPECT_FALSE(descriptor.is_open());
    EXPECT_FALSE(is_open(value));
}

TEST(DescriptorTest, CloseThatFailsSaysOfWhat) {
    const auto value = opened();
    Descriptor descriptor(value);

    (void)::close(value);

    try {
        descriptor.close("the file");
        FAIL() << "A descriptor closed already cannot be closed";
    } catch (const system_error& error) {
        EXPECT_EQ(error.code().value(), EBADF);
        EXPECT_EQ(string(error.what()).rfind("Cannot write the file", 0), 0U);
    }
}
