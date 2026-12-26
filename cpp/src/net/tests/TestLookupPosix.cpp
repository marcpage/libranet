#include <gtest/gtest.h>

#include <netdb.h>
#include <sys/socket.h>

#include "net/LookupPosix.hpp"

using net::AddrInfoPtr;
using net::NameInfo;

TEST(NameInfoTest, HostAndServiceAreNumbers) {
    addrinfo hints{};
    addrinfo* found = nullptr;

    hints.ai_flags = AI_NUMERICHOST | AI_NUMERICSERV;
    hints.ai_socktype = SOCK_STREAM;

    ASSERT_EQ(::getaddrinfo("127.0.0.1", "80", &hints, &found), 0);

    const AddrInfoPtr addresses(found);
    const auto info = NameInfo::of(addresses->ai_addr, addresses->ai_addrlen);

    EXPECT_EQ(info.error, 0);
    EXPECT_EQ(info.host, "127.0.0.1");
    EXPECT_EQ(info.service, "80");
}

TEST(NameInfoTest, UnknownFamilyHasNoNames) {
    sockaddr address{};

    address.sa_family = AF_UNSPEC;

    const auto info = NameInfo::of(&address, sizeof(address));

    EXPECT_NE(info.error, 0);
    EXPECT_TRUE(info.host.empty());
    EXPECT_TRUE(info.service.empty());
}
