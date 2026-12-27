#include <gtest/gtest.h>
#include <string>

#include "peer/DataPath.hpp"
#include "storage/Identifier.hpp"

using peer::DataPath;
using std::string;
using storage::Identifier;

TEST(DataPathTest, IsWhereANodeServesTheContent) {
    const string name =
        "sha256/2cf24dba5fb0a30e26e83b2ac5b9e29e1b161e5c1fa7425e73043362938b9824";

    EXPECT_EQ(DataPath::of(Identifier::parse(name)), "/data/" + name);
}
