#include <gtest/gtest.h>
#include <string>

#include "storage/StorageFull.hpp"

using std::string;
using storage::StorageFull;

TEST(StorageFullTest, SaysWhetherItIs) {
    EXPECT_EQ(string(StorageFull{true}), "full");
    EXPECT_EQ(string(StorageFull{false}), "not full");
    EXPECT_EQ(string(StorageFull::name), "storage.full");
}
