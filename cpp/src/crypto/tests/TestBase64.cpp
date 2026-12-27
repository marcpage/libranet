#include <gtest/gtest.h>
#include <algorithm>
#include <cstddef>
#include <stdexcept>
#include <string>
#include <vector>

#include "crypto/Base64.hpp"

using crypto::Base64;
using std::byte;
using std::invalid_argument;
using std::string;
using std::transform;
using std::vector;

TEST(Base64Test, EncodeString) {
    EXPECT_EQ(Base64::encode("Hello, World!"), "SGVsbG8sIFdvcmxkIQ==");
}

TEST(Base64Test, EncodeBytes) {
    const vector<byte> bytes = {byte{'a'}, byte{'b'}, byte{'c'}};

    EXPECT_EQ(Base64::encode(bytes), "YWJj");
}

TEST(Base64Test, DecodeValid) {
    const vector<byte> decoded = Base64::decode("SGVsbG8sIFdvcmxkIQ==");
    string decoded_string(decoded.size(), '\0');

    transform(decoded.begin(), decoded.end(), decoded_string.begin(),
              [](byte byte_item) { return static_cast<char>(byte_item); });

    EXPECT_EQ(decoded_string, "Hello, World!");
}

TEST(Base64Test, DecodeInvalidLength) {
    // Length not a multiple of 4
    EXPECT_THROW((void)Base64::decode("abc"), invalid_argument);
}

TEST(Base64Test, DecodeInvalidCharacter) {
    // Contains '$' which is not part of the Base64 alphabet
    EXPECT_THROW((void)Base64::decode("AB$D"), invalid_argument);
}
