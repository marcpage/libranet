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
