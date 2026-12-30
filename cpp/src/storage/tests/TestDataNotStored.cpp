#include <gtest/gtest.h>
#include <string>

#include "storage/DataNotStored.hpp"
#include "storage/Identifier.hpp"

using std::string;
using storage::DataNotStored;
using storage::Identifier;

namespace {

// The SHA-256 digest of "hello", as `shasum -a 256` gives it.
constexpr auto hello_hash = "2cf24dba5fb0a30e26e83b2ac5b9e29e1b161e5c1fa7425e73043362938b9824";

} // namespace

TEST(DataNotStoredTest, SaysWhat) {
    const DataNotStored not_stored{Identifier("sha256", hello_hash)};

    EXPECT_EQ(string(not_stored),
              "sha256/2cf24dba5fb0a30e26e83b2ac5b9e29e1b161e5c1fa7425e73043362938b9824");
    EXPECT_EQ(string(DataNotStored::name), "data.not_stored");
}
