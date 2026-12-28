#include <gtest/gtest.h>

#include "protocol/HostName.hpp"

using protocol::HostName;

TEST(HostNameTest, NamesAndAddressesAreHosts) {
    for (const auto* const host : {"example.com", "a_b~c-1", "192.0.2.1", "::1", "2001:db8::1"}) {
        EXPECT_TRUE(HostName::is_host(host)) << host;
    }
}

TEST(HostNameTest, AnythingElseIsNot) {
    for (const auto* const host : {"", "a b", "a%20b", "[::1]", "a:b", "caf\u00e9"}) {
        EXPECT_FALSE(HostName::is_host(host)) << host;
    }
}
