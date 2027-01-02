#include <gtest/gtest.h>
#include <optional>
#include <stdexcept>
#include <string>

#include "protocol/RequestPassword.hpp"
#include "types/Json.hpp"

using protocol::RequestPassword;
using std::invalid_argument;
using std::nullopt;
using std::string;
using types::Json;

TEST(RequestPasswordTest, PasswordIsWhatTheRequestGives) {
    const Json request(Json::Object{{"password", "correct horse"}});

    EXPECT_EQ(RequestPassword::password_in(request, "A build"), "correct horse");
}

TEST(RequestPasswordTest, PasswordLeftOutOrNullIsNone) {
    const Json null_password(Json::Object{{"password", nullptr}});

    EXPECT_EQ(RequestPassword::password_in(Json(Json::Object()), "A build"), nullopt);
    EXPECT_EQ(RequestPassword::password_in(null_password, "A build"), nullopt);
}

TEST(RequestPasswordTest, PasswordThatIsNotAStringIsRefusedNamingTheRequest) {
    try {
        (void)RequestPassword::password_in(Json(Json::Object{{"password", 1}}), "An export");
        FAIL() << "A password must be a string";
    } catch (const invalid_argument& error) {
        EXPECT_EQ(string(error.what()), R"(An export's "password" must be a string)");
    }
}

TEST(RequestPasswordTest, EmptyPasswordIsRefused) {
    EXPECT_EQ(RequestPassword::not_empty(nullopt), nullopt);
    EXPECT_EQ(RequestPassword::not_empty("correct horse"), "correct horse");
    EXPECT_THROW((void)RequestPassword::not_empty(""), invalid_argument);
}

TEST(RequestPasswordTest, NewPasswordOfEightCharactersIsTaken) {
    EXPECT_NO_THROW(RequestPassword::check_new("12345678"));
    EXPECT_NO_THROW(RequestPassword::check_new("\u00e9\u00e9\u00e9\u00e9\u00e9\u00e9\u00e9\u00e9"));
}

TEST(RequestPasswordTest, ShorterNewPasswordIsRefused) {
    EXPECT_THROW(RequestPassword::check_new(""), invalid_argument);
    EXPECT_THROW(RequestPassword::check_new("1234567"), invalid_argument);
    // Eight bytes, but four characters.
    EXPECT_THROW(RequestPassword::check_new("\u00e9\u00e9\u00e9\u00e9"), invalid_argument);
}

// Eight characters as given, but seven once composed.
TEST(RequestPasswordTest, NewPasswordIsMeasuredInNfc) {
    EXPECT_THROW(RequestPassword::check_new("e\u0301xxxxxx"), invalid_argument);
}

TEST(RequestPasswordTest, NewPasswordThatIsNotUtf8IsRefused) {
    EXPECT_THROW(RequestPassword::check_new("12345678\xff"), invalid_argument);
}
