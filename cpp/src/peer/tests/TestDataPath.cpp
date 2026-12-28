#include <gtest/gtest.h>
#include <string>

#include "peer/DataPath.hpp"
#include "storage/Identifier.hpp"

using peer::DataPath;
using std::string;
using storage::Identifier;

namespace {

constexpr auto name = "sha256/2cf24dba5fb0a30e26e83b2ac5b9e29e1b161e5c1fa7425e73043362938b9824";

} // namespace

TEST(DataPathTest, IsWhereANodeServesTheContent) {
    EXPECT_EQ(DataPath::of(Identifier::parse(name)), "/data/" + string(name));
}

TEST(DataPathTest, GetAndPutAreOfTheContent) {
    const auto identifier = Identifier::parse(name);
    const auto get = DataPath::get(identifier);
    const auto put = DataPath::put(identifier, "hello");

    EXPECT_EQ(get.request_line(), "GET /data/" + string(name));
    EXPECT_EQ(get.body(), "");
    EXPECT_EQ(put.request_line(), "PUT /data/" + string(name));
    EXPECT_EQ(put.body(), "hello");
    EXPECT_EQ(put.headers().get("Content-Type"), "application/octet-stream");
}
