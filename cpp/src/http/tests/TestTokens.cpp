#include <gtest/gtest.h>

#include <string>

#include "http/Tokens.hpp"

using http::Tokens;

// RFC 9110 §5.6.2: a tchar is any visible ASCII character but a delimiter.
TEST(TokensTest, EveryVisibleCharacterButADelimiterIsAToken) {
    const std::string delimiters = R"("(),/:;<=>?@[\]{})";

    for (char character = '!'; character <= '~'; ++character) {
        EXPECT_EQ(Tokens::is_token(std::string(1, character)),
                  std::string::npos == delimiters.find(character))
            << character;
    }
}

TEST(TokensTest, TokenHasNoOtherCharacter) {
    EXPECT_TRUE(Tokens::is_token("Content-Type"));
    EXPECT_FALSE(Tokens::is_token(""));
    EXPECT_FALSE(Tokens::is_token("G T"));
    EXPECT_FALSE(Tokens::is_token(" GET"));
    EXPECT_FALSE(Tokens::is_token("GET\r\n"));
    EXPECT_FALSE(Tokens::is_token(std::string(1, '\0')));
    EXPECT_FALSE(Tokens::is_token("\x7F"));
    EXPECT_FALSE(Tokens::is_token("fl\u00e4c"));
}
