#include <gtest/gtest.h>
#include <cstddef>
#include <stdexcept>
#include <string>

#include "bundle/Cipher.hpp"
#include "crypto/IEncryptKey.hpp"

using bundle::Cipher;
using crypto::IEncryptKey;
using std::byte;
using std::invalid_argument;
using std::string;

TEST(CipherTest, NoOptionNamesAnInitializationVectorOfZeros) {
    EXPECT_EQ(Cipher::initialization_vector_of("", "An IV"), Cipher::Data(16));
}

TEST(CipherTest, OptionNamesTheInitializationVectorInHex) {
    const auto named =
        Cipher::initialization_vector_of("-IV:000102030405060708090a0b0c0d0e0f", "An IV");

    ASSERT_EQ(named.size(), 16U);
    EXPECT_EQ(named.front(), byte{0x00});
    EXPECT_EQ(named.back(), byte{0x0F});
}

TEST(CipherTest, InitializationVectorOfAnotherSizeIsRefusedByName) {
    try {
        (void)Cipher::initialization_vector_of("-IV:0001", "A part's IV");
        FAIL() << "An IV of two bytes must be refused";
    } catch (const invalid_argument& error) {
        EXPECT_EQ(string(error.what()).rfind("A part's IV", 0), 0U);
    }
}

TEST(CipherTest, WhatIsEncryptedUnderAKeyIsDecryptedUnderIt) {
    const Cipher::Data key(IEncryptKey::aes_256_key_size, byte{0x01});
    const Cipher::Data initialization_vector(IEncryptKey::aes_block_size);
    const string text = "Seventeen letters";

    const auto ciphertext = Cipher::with_key(key)->encrypt(text, initialization_vector);

    EXPECT_EQ(ciphertext.size(), 32U);
    EXPECT_EQ(Cipher::with_key(key)->decrypt(ciphertext, initialization_vector), text);
}
