#include <gtest/gtest.h>
#include <cstddef>
#include <stdexcept>
#include <string>
#include <string_view>
#include <variant>

#include "protocol/Credentials.hpp"
#include "protocol/DropRequest.hpp"
#include "storage/Identifier.hpp"
#include "types/Converter.hpp"

using protocol::Credentials;
using protocol::DropRequest;
using std::byte;
using std::get;
using std::holds_alternative;
using std::invalid_argument;
using std::monostate;
using std::string;
using std::string_view;
using storage::Identifier;
using types::Converter;

namespace {

using Milliseconds = DropRequest::Milliseconds;

constexpr auto person =
    "sha256/aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";

// Why DropRequest::parse() turns text down, or "" when it does not.
string refusal_of(string_view text) {
    try {
        (void)DropRequest::parse(text);
    } catch (const invalid_argument& error) {
        return error.what();
    }

    return "";
}

// A request for a small drop, with members added to it.
string with(const string& members) {
    return R"({"target": "t", "seconds": 1, )" + members + "}";
}

// As with(), but for a drop that is to be encrypted.
string encrypting(const string& encrypt) {
    return with(R"("text": "x", "encrypt": )" + encrypt);
}

} // namespace

TEST(DropRequestTest, DropOfTextIsReadFromJson) {
    const auto request = DropRequest::parse(
        R"({"target": "user:alice", "text": "h\u00e9llo", "seconds": 5, "minimum_bits": 16})");

    EXPECT_EQ(request.target(), "user:alice");
    EXPECT_EQ(request.content(), Converter::bytes_of("h\u00e9llo"));
    EXPECT_EQ(request.search_ms(), Milliseconds(5'000));
    EXPECT_EQ(request.minimum_bits(), 16);
    EXPECT_TRUE(holds_alternative<monostate>(request.encryption()));
}

TEST(DropRequestTest, DropOfBase64IsOfTheBytesItEncodes) {
    const auto request =
        DropRequest::parse(R"({"target": "t", "base64": "AP+A", "seconds": 0.5})");
    const DropRequest::Content expected{byte{0x00}, byte{0xFF}, byte{0x80}};

    EXPECT_EQ(request.content(), expected);
    EXPECT_EQ(request.search_ms(), Milliseconds(500));
}

TEST(DropRequestTest, MinimumBitsIsZeroWhenLeftOut) {
    EXPECT_EQ(DropRequest::parse(with(R"("text": "x")")).minimum_bits(), 0);
}

TEST(DropRequestTest, ContentMayBeEmpty) {
    EXPECT_TRUE(DropRequest::parse(with(R"("text": "")")).content().empty());
    EXPECT_TRUE(DropRequest::parse(with(R"("base64": "")")).content().empty());
}

TEST(DropRequestTest, NullIsAsLeftOutForContentAndEncryption) {
    const auto request =
        DropRequest::parse(with(R"("text": "x", "base64": null, "encrypt": null)"));

    EXPECT_EQ(request.content(), Converter::bytes_of("x"));
    EXPECT_TRUE(holds_alternative<monostate>(request.encryption()));
}

TEST(DropRequestTest, TextThatIsNotAnObjectWithATargetIsRefused) {
    const string no_target =
        R"(A drop must be a JSON object whose "target" is a string, not empty)";

    EXPECT_EQ(refusal_of("[]"), no_target);
    EXPECT_EQ(refusal_of(R"({"text": "x", "seconds": 1})"), no_target);
    EXPECT_EQ(refusal_of(R"({"target": "", "text": "x", "seconds": 1})"), no_target);
    EXPECT_EQ(refusal_of(R"({"target": 7, "text": "x", "seconds": 1})"), no_target);
    EXPECT_FALSE(refusal_of("").empty());
}

TEST(DropRequestTest, TextThatIsNotUtf8IsRefused) {
    EXPECT_EQ(refusal_of("{\"target\": \"\xff\", \"text\": \"x\", \"seconds\": 1}"),
              "A drop must be text in UTF-8");
    EXPECT_FALSE(refusal_of(with(R"("text": "\udfff")")).empty());
}

TEST(DropRequestTest, SecondsThatAreNotANumberAreRefused) {
    const string not_a_number = R"(A drop's "seconds" must be a number)";

    EXPECT_EQ(refusal_of(R"({"target": "t", "text": "x"})"), not_a_number);
    EXPECT_EQ(refusal_of(R"({"target": "t", "text": "x", "seconds": "5"})"), not_a_number);
    EXPECT_EQ(refusal_of(R"({"target": "t", "text": "x", "seconds": true})"), not_a_number);
}

TEST(DropRequestTest, SecondsThatAreOutOfRangeAreRefused) {
    const string out_of_range = R"(A drop's "seconds" must be from 0 to 1000000000)";
    const auto content = Converter::bytes_of("x");

    EXPECT_EQ(refusal_of(R"({"target": "t", "text": "x", "seconds": -0.5})"),
              out_of_range);
    EXPECT_EQ(refusal_of(R"({"target": "t", "text": "x", "seconds": -0.0001})"), out_of_range);
    EXPECT_EQ(refusal_of(R"({"target": "t", "text": "x", "seconds": 1e300})"), out_of_range);
    EXPECT_FALSE(refusal_of(R"({"target": "t", "text": "x", "seconds": 1e999})").empty());
    EXPECT_THROW(DropRequest("t", content, Milliseconds(-1)),
                 invalid_argument);
    EXPECT_THROW(DropRequest("t", content, Milliseconds::max()),
                 invalid_argument);
    EXPECT_EQ(refusal_of(R"({"target": "t", "text": "x", "seconds": 0})"), "");
}

TEST(DropRequestTest, MinimumBitsThatAreNotAnIntegerAreRefused) {
    const string not_an_integer = R"(A drop's "minimum_bits" must be an integer)";

    EXPECT_EQ(refusal_of(with(R"("text": "x", "minimum_bits": 1.5)")), not_an_integer);
    EXPECT_EQ(refusal_of(with(R"("text": "x", "minimum_bits": true)")), not_an_integer);
    EXPECT_EQ(refusal_of(with(R"("text": "x", "minimum_bits": null)")), not_an_integer);
}

TEST(DropRequestTest, MinimumBitsAreNoMoreThanAHashHas) {
    const string out_of_range = R"(A drop's "minimum_bits" must be from 0 to 256)";

    EXPECT_EQ(DropRequest::parse(with(R"("text": "x", "minimum_bits": 256)")).minimum_bits(), 256);
    EXPECT_EQ(refusal_of(with(R"("text": "x", "minimum_bits": 257)")), out_of_range);
    EXPECT_EQ(refusal_of(with(R"("text": "x", "minimum_bits": -1)")), out_of_range);
}

TEST(DropRequestTest, ContentThatIsNotOneStringIsRefused) {
    const string not_one = R"(A drop's content must be given as "text" or as "base64", a string)";

    EXPECT_EQ(refusal_of(R"({"target": "t", "seconds": 1})"), not_one);
    EXPECT_EQ(refusal_of(with(R"("text": "x", "base64": "eA==")")), not_one);
    EXPECT_EQ(refusal_of(with(R"("text": 5)")), not_one);
    EXPECT_EQ(refusal_of(with(R"("base64": 5)")), not_one);
}

TEST(DropRequestTest, ContentThatIsNotBase64IsRefused) {
    const string not_base64 = R"(A drop's "base64" is not base64)";

    EXPECT_EQ(refusal_of(with(R"("base64": "not base64!!")")), not_base64);
    EXPECT_EQ(refusal_of(with(R"("base64": "eA")")), not_base64);
    EXPECT_EQ(refusal_of(with(R"("base64": "eA==eA==")")), not_base64);
    EXPECT_EQ(refusal_of(with(R"("base64": "eA=A")")), not_base64);
}

TEST(DropRequestTest, EncryptionForAPersonNamesThemByTheirId) {
    const auto request = DropRequest::parse(encrypting(R"({"for": ")" + string(person) + R"("})"));

    EXPECT_EQ(get<Identifier>(request.encryption()), Identifier::parse(person));
}

TEST(DropRequestTest, EncryptionByAPasswordHoldsTheCredentialsAsGiven) {
    const auto request =
        DropRequest::parse(encrypting(R"({"username": " Alice ", "password": "12345678"})"));
    const auto& credentials = get<Credentials>(request.encryption());

    EXPECT_EQ(credentials.username(), " Alice ");
    EXPECT_EQ(credentials.password(), "12345678");
}

TEST(DropRequestTest, EncryptionThatIsNeitherKindIsRefused) {
    const string neither =
        R"(A drop's "encrypt" must be {"for": id} or {"username": name, "password": password})";

    EXPECT_EQ(refusal_of(encrypting(R"("sha256/x")")), neither);
    EXPECT_EQ(refusal_of(encrypting("{}")), neither);
    EXPECT_EQ(refusal_of(encrypting("[1, 2]")), neither);
    EXPECT_EQ(refusal_of(encrypting(R"({"for": "x", "username": "alice"})")),
              neither);
    EXPECT_EQ(refusal_of(encrypting(R"({"username": "alice"})")), neither);
    EXPECT_EQ(refusal_of(encrypting(
                  R"({"username": "alice", "password": "correct horse", "other": 1})")),
              neither);
}

TEST(DropRequestTest, EncryptionForWhatNamesNoPersonIsRefused) {
    const string names_none = R"(A drop's "for" names no person: )";

    EXPECT_EQ(refusal_of(encrypting(R"({"for": 7})")), R"(A drop's "for" must be a string)");
    EXPECT_EQ(refusal_of(encrypting(R"({"for": "not an id"})")).rfind(names_none, 0), 0);
    EXPECT_EQ(refusal_of(encrypting(R"({"for": "sha999/abcd"})")).rfind(names_none, 0), 0);
}

TEST(DropRequestTest, EncryptionByCredentialsThatAreNotStringsIsRefused) {
    EXPECT_FALSE(refusal_of(encrypting(R"({"username": 7, "password": "correct horse"})")).empty());
    EXPECT_FALSE(refusal_of(encrypting(R"({"username": "alice", "password": 12345678})")).empty());
}

TEST(DropRequestTest, EncryptionByAShortPasswordIsRefusedWithoutGivingIt) {
    const auto refusal =
        refusal_of(encrypting(R"({"username": "alice", "password": "secret"})"));

    EXPECT_EQ(refusal, "A new password must be at least 8 characters");
    EXPECT_THROW(DropRequest("t", Converter::bytes_of("x"), Milliseconds(1), 0,
                             Credentials("alice", "secret")),
                 invalid_argument);
}

TEST(DropRequestTest, TextForTheLogLeavesOutTheContentAndPassword) {
    const auto content = Converter::bytes_of("hello");

    EXPECT_EQ(string(DropRequest("user:alice", content, Milliseconds(5'000), 16)),
              "drop of 5 bytes at user:alice, searching 5000 ms and for 16 bits");
    EXPECT_EQ(string(DropRequest("t", content, Milliseconds(500), 0, Identifier::parse(person))),
              "drop of 5 bytes at t, searching 500 ms and for 0 bits, encrypted for "
                  + string(person));
    EXPECT_EQ(string(DropRequest("t", content, Milliseconds(5'000), 0,
                                 Credentials("alice", "correct horse"))),
              "drop of 5 bytes at t, searching 5000 ms and for 0 bits, "
              "encrypted by the credentials of alice");
}
