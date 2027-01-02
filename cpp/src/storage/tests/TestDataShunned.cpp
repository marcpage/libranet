#include <gtest/gtest.h>
#include <string>

#include "storage/DataShunned.hpp"
#include "storage/Identifier.hpp"
#include "storage/tests/Fixtures.hpp"

using fixtures::hello_hash;
using std::string;
using storage::DataShunned;
using storage::Identifier;

TEST(DataShunnedTest, SaysWhat) {
    const DataShunned shunned{Identifier("sha256", hello_hash)};

    EXPECT_EQ(string(shunned),
              "sha256/2cf24dba5fb0a30e26e83b2ac5b9e29e1b161e5c1fa7425e73043362938b9824");
    EXPECT_EQ(string(DataShunned::name), "data.shunned");
}
