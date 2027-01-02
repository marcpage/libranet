#include <gtest/gtest.h>
#include <cstddef>
#include <regex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "bundle/Protection.hpp"
#include "crypto/IEncryptKey.hpp"
#include "crypto/IHasher.hpp"
#include "storage/Zlib.hpp"
#include "types/Converter.hpp"

using bundle::Protection;
using crypto::IEncryptKey;
using crypto::IHasher;
using std::byte;
using std::invalid_argument;
using std::regex;
using std::regex_match;
using std::size_t;
using std::string;
using std::string_view;
using storage::Zlib;
using types::Converter;

namespace {

using Data = std::vector<byte>;

// Enough for a test's bundle to decompress to.
constexpr size_t enough = 1'024;

// A bundle, and what the Python node made of it, with its PasswordKey: by a
// password alone; by one that is not text; and by a username and password
// beyond ASCII, the second time with an IV of its own.
constexpr string_view bundle_json =
    R"({"contents":["sha256/0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"],)"
    R"("metadata":{"size":13}})";

constexpr string_view sha256_scheme = "PW-SHA256-AES256-CBC";
constexpr string_view password = "correct horse battery staple";
constexpr string_view password_ciphertext =
    "ac4801e1ea66c15696b4cb58a6aa668ba73e2b077654286ca39f52b1be06071dc4befec80b91f048"
    "391a02e80df1abb15119e16d030d2299db5a504a9837b538aa4cea0ba68eb702cce50da8a58a194b";
constexpr string_view binary_password("\xff\0secret", 8);
constexpr string_view binary_password_ciphertext =
    "2a74758f609072a4fa1261bb640d51f9d8cfae372873467744bd86f58e55863b7bc9ab491b6d209c"
    "6475d95ab7232131743e261533276794a618d6eee01d864cdcf5db9b8f354fdf96e9e18b10857c1d";

constexpr string_view argon2id_scheme = "PW-ARGON2ID-AES256-CBC";
constexpr Protection::Credentials user{"Am\u00e9lie", "caf\u00e9 \U0001F3AC"};
constexpr string_view user_ciphertext =
    "d4966ea3867958f239e8042268741f61e76fdf729babecf3cf47ca0a78b9be639fa302eb873b101f"
    "f8e9dd82d00652081a503063b6ce308026854526774a5895a04422b0bd02568643b4f3a8c230a720";
constexpr string_view vector_option = "-IV:000102030405060708090a0b0c0d0e0f";
constexpr string_view vector_ciphertext =
    "3df4b901e8ed8abd826ce19d3382704a21738ef22cec13899dc97f8965707ce0d742697832544d95"
    "68b43b7cff7e39d7df1e3b47e36b528f387096b265969d482def2fdc543543004ef30751a3d586b7";

// The bytes that lowercase hex names, as text.
string bytes(string_view hex) {
    constexpr size_t digits_per_byte = 2;
    string data;

    for (size_t start = 0; start < hex.size(); start += digits_per_byte) {
        data.push_back(
            static_cast<char>(Converter::parse_hex(hex.substr(start, digits_per_byte))));
    }

    return data;
}

// ciphertext with descriptor after it, as it is stored.
string stored(const string& ciphertext, string_view descriptor) {
    return ciphertext + '\0' + string(descriptor);
}

// What plaintext is stored as, whatever it is, encrypted by password alone.
string encrypted(string_view plaintext, string_view descriptor = sha256_scheme,
                 const Data& vector = {}) {
    const auto hash = IHasher::Sha256()->digest(Converter::bytes_of(password));
    const auto key = IEncryptKey::Aes(hash, IEncryptKey::AesMode::Cbc,
                                      IEncryptKey::AesPadding::Pkcs7);

    return stored(Converter::text_of(key->encrypt(plaintext, vector)), descriptor);
}

// text as a zlib stream, in text.
string zlib_of(string_view text) {
    return Converter::text_of(Zlib::compress(Converter::bytes_of(text), Zlib::max_level));
}

string opened(string_view data, const Protection::Credentials& credentials) {
    return Protection::parse(data).open(credentials, enough);
}

string opened(string_view data, const Protection::Key& key) {
    return key.open(Protection::parse(data), enough);
}

// Whether Protection::parse() turns down data, giving reason among its why.
bool refused(string_view data, const string& reason) {
    try {
        (void)Protection::parse(data);
    } catch (const invalid_argument& error) {
        return string(error.what()).find(reason) != string::npos;
    }

    return false;
}

// Whether opening data is refused, giving reason among its why, and not
// showing the password.
bool not_opened(string_view data, const Protection::Credentials& credentials,
                const string& reason, size_t limit = enough) {
    const auto protection = Protection::parse(data);

    try {
        (void)protection.open(credentials, limit);
    } catch (const invalid_argument& error) {
        const string why = error.what();

        return why.find(reason) != string::npos
               && string::npos == why.find(credentials.password);
    }

    return false;
}

// Whether key is refused, giving reason among its why.
bool not_opened(string_view data, const Protection::Key& key, const string& reason,
                size_t limit = enough) {
    const auto protection = Protection::parse(data);

    try {
        (void)key.open(protection, limit);
    } catch (const invalid_argument& error) {
        return string(error.what()).find(reason) != string::npos;
    }

    return false;
}

} // namespace

TEST(ProtectionTest, OpensWithAPassword) {
    EXPECT_EQ(opened(stored(bytes(password_ciphertext), sha256_scheme), {"", password}),
              bundle_json);
}

TEST(ProtectionTest, ProtectsAsThePythonNodeDoes) {
    EXPECT_EQ(Protection::protect(bundle_json, password),
              stored(bytes(password_ciphertext), sha256_scheme));
    EXPECT_EQ(Protection::protect(bundle_json, binary_password),
              stored(bytes(binary_password_ciphertext), sha256_scheme));
}

TEST(ProtectionTest, OpensWhatItProtects) {
    EXPECT_EQ(opened(Protection::protect(bundle_json, password), {"", password}), bundle_json);
    EXPECT_EQ(opened(Protection::protect("", ""), {"", ""}), "");
}

// The username plays no part in the key.
TEST(ProtectionTest, UsernameIsNotUsedWithAPasswordAlone) {
    EXPECT_EQ(opened(stored(bytes(password_ciphertext), sha256_scheme), {"alice", password}),
              bundle_json);
}

// One a machine made, as a backup's is, need not be text (BundleSpecification
// §6.2), so it is not normalized.
TEST(ProtectionTest, PasswordAloneMayBeAnyBytes) {
    EXPECT_EQ(opened(stored(bytes(binary_password_ciphertext), sha256_scheme),
                     {"", binary_password}),
              bundle_json);
}

TEST(ProtectionTest, OpensWithAUsernameAndPassword) {
    EXPECT_EQ(opened(stored(bytes(user_ciphertext), argon2id_scheme), user), bundle_json);
}

// As they come from a keyboard that composes neither (BundleSpecification
// §6.2.1).
TEST(ProtectionTest, UsernameAndPasswordAreNormalized) {
    EXPECT_EQ(opened(stored(bytes(user_ciphertext), argon2id_scheme),
                     {"Ame\u0301lie", "cafe\u0301 \U0001F3AC"}),
              bundle_json);
}

TEST(ProtectionTest, OpensWithTheIvItNames) {
    const auto descriptor = string(argon2id_scheme) + string(vector_option);

    EXPECT_EQ(opened(stored(bytes(vector_ciphertext), descriptor), user), bundle_json);
}

TEST(ProtectionTest, IvIsReadInEitherCase) {
    const auto vector = Converter::bytes_of(bytes("a0b1c2d3e4f5a0b1c2d3e4f5a0b1c2d3"));
    const auto scheme = string(sha256_scheme);

    EXPECT_EQ(opened(encrypted("{}", scheme + "-IV:a0b1c2d3e4f5a0b1c2d3e4f5a0b1c2d3", vector),
                     {"", password}),
              "{}");
    EXPECT_EQ(opened(encrypted("{}", scheme + "-IV:A0B1C2D3E4F5A0B1C2D3E4F5A0B1C2D3", vector),
                     {"", password}),
              "{}");
}

// As one tried on every block found at a drop is (BundleSpecification §6.2.1).
TEST(ProtectionTest, KeyDerivedOnceOpensManyBlocks) {
    const Protection::Key key(Protection::Derivation::Argon2id, user);
    const auto descriptor = string(argon2id_scheme) + string(vector_option);

    EXPECT_EQ(opened(stored(bytes(user_ciphertext), argon2id_scheme), key), bundle_json);
    EXPECT_EQ(opened(stored(bytes(vector_ciphertext), descriptor), key), bundle_json);
}

TEST(ProtectionTest, MovedKeyStillOpens) {
    Protection::Key key(Protection::Derivation::Sha256, {"", password});
    const auto moved = std::move(key);

    EXPECT_EQ(opened(stored(bytes(password_ciphertext), sha256_scheme), moved), bundle_json);
}

TEST(ProtectionTest, KeyProtectsAsThePythonNodeDoes) {
    const Protection::Key password_key(Protection::Derivation::Sha256, {"", password});
    const Protection::Key user_key(Protection::Derivation::Argon2id, user);

    EXPECT_EQ(password_key.protect(bundle_json),
              stored(bytes(password_ciphertext), sha256_scheme));
    EXPECT_EQ(user_key.protect(bundle_json), stored(bytes(user_ciphertext), argon2id_scheme));
}

TEST(ProtectionTest, KeyProtectsWithARandomIv) {
    const Protection::Key key(Protection::Derivation::Sha256, {"", password});
    const auto first = key.protect(bundle_json, Protection::InitializationVector::Random);
    const auto second = key.protect(bundle_json, Protection::InitializationVector::Random);
    const auto ciphertext_size = bytes(password_ciphertext).size();

    // The IV is named as it was used, or the first block would not decrypt.
    EXPECT_EQ(opened(first, key), bundle_json);
    EXPECT_EQ(opened(second, key), bundle_json);
    EXPECT_NE(first.substr(0, ciphertext_size), second.substr(0, ciphertext_size));
    // In lower case (BundleSpecification §6.1).
    EXPECT_TRUE(regex_match(first.substr(ciphertext_size + 1),
                            regex(string(sha256_scheme) + "-IV:[0-9a-f]{32}")));
}

TEST(ProtectionTest, KeyOfAnotherDerivationIsRefused) {
    const Protection::Key key(Protection::Derivation::Sha256, {"", password});
    const auto data = stored(bytes(user_ciphertext), argon2id_scheme);

    EXPECT_TRUE(not_opened(data, key, "needs a key derived another way"));
}

TEST(ProtectionTest, WrongKeyIsRefused) {
    const Protection::Key key(Protection::Derivation::Sha256, {"", "wrong password"});
    const auto data = stored(bytes(password_ciphertext), sha256_scheme);

    EXPECT_TRUE(not_opened(data, key, "does not open"));
}

TEST(ProtectionTest, KeyOpensOnlyWithinTheLimit) {
    const Protection::Key key(Protection::Derivation::Sha256, {"", password});
    const auto data = stored(bytes(password_ciphertext), sha256_scheme);

    EXPECT_EQ(key.open(Protection::parse(data), bundle_json.size()), bundle_json);
    EXPECT_TRUE(not_opened(data, key, "over 110 bytes", bundle_json.size() - 1));
}

TEST(ProtectionTest, KeyOfAUserMustBeOfUtf8) {
    EXPECT_THROW(Protection::Key(Protection::Derivation::Argon2id, {"\xff", user.password}),
                 invalid_argument);
    EXPECT_THROW(Protection::Key(Protection::Derivation::Argon2id, {user.username, "\xff"}),
                 invalid_argument);
}

TEST(ProtectionTest, NonceOfADropIsStripped) {
    const auto data = stored(bytes(password_ciphertext), sha256_scheme) + '\0';

    EXPECT_EQ(opened(data + "1234", {"", password}), bundle_json);
    // The first the Python node tries.
    EXPECT_EQ(opened(data, {"", password}), bundle_json);
}

TEST(ProtectionTest, OpensWhatWasNotCompressed) {
    EXPECT_EQ(opened(encrypted(bundle_json), {"", password}), bundle_json);
}

// As a block a page has the node encrypt may (HttpApi §11.6).
TEST(ProtectionTest, WhatWasCompressedNeedNotBeJson) {
    EXPECT_EQ(opened(encrypted(zlib_of("not JSON")), {"", password}), "not JSON");
}

TEST(ProtectionTest, DecompressesOnlyWithinTheLimit) {
    const auto data = stored(bytes(password_ciphertext), sha256_scheme);
    const Protection::Credentials credentials{"", password};

    EXPECT_EQ(Protection::parse(data).open(credentials, bundle_json.size()), bundle_json);
    EXPECT_TRUE(not_opened(data, credentials, "over 110 bytes", bundle_json.size() - 1));
}

TEST(ProtectionTest, WrongPasswordIsRefused) {
    const string reason = "does not open";
    const auto data = stored(bytes(password_ciphertext), sha256_scheme);

    EXPECT_TRUE(not_opened(data, {"", "wrong password"}, reason));
    // Padded as it should be, though it holds nothing that was protected, as
    // one wrong password in 256 finds.
    EXPECT_TRUE(not_opened(encrypted("neither JSON nor a stream"), {"", password}, reason));
    EXPECT_TRUE(not_opened(encrypted(zlib_of("{}") + "more"), {"", password}, reason));
    EXPECT_TRUE(not_opened(encrypted(""), {"", password}, reason));
}

TEST(ProtectionTest, WrongUsernameOrPasswordIsRefused) {
    const string reason = "does not open";
    const auto data = stored(bytes(user_ciphertext), argon2id_scheme);

    EXPECT_TRUE(not_opened(data, {"Amelie", user.password}, reason));
    EXPECT_TRUE(not_opened(data, {user.username, "wrong password"}, reason));
}

TEST(ProtectionTest, UsernameAndPasswordMustBeUtf8) {
    const auto data = stored(bytes(user_ciphertext), argon2id_scheme);

    EXPECT_TRUE(not_opened(data, {"\xff", user.password}, "must be UTF-8"));
    EXPECT_TRUE(not_opened(data, {user.username, "\xff"}, "must be UTF-8"));
}

TEST(ProtectionTest, WhatIsNotProtectedIsRefused) {
    const string reason = "must end in a NUL and a descriptor";

    EXPECT_TRUE(refused("", reason));
    EXPECT_TRUE(refused(bundle_json, reason));
    EXPECT_TRUE(refused(sha256_scheme, reason));
    EXPECT_TRUE(refused(stored("two", stored("zero", "bytes")), reason));
    EXPECT_TRUE(refused(stored(string(bundle_json), "1234"), reason));
}

TEST(ProtectionTest, OtherSchemesAreRefused) {
    const string reason = "must be PW-SHA256-AES256-CBC or PW-ARGON2ID-AES256-CBC";
    const auto ciphertext = bytes(password_ciphertext);

    EXPECT_TRUE(refused(stored(ciphertext, "PW-SHA512-AES256-CBC"), reason));
    EXPECT_TRUE(refused(stored(ciphertext, "PW-SHA256-AES128-CBC"), reason));
    EXPECT_TRUE(refused(stored(ciphertext, "PW-SHA256-AES256-GCM"), reason));
    EXPECT_TRUE(refused(stored(ciphertext, "PW-SHA256-AES256"), reason));
    EXPECT_TRUE(refused(stored(ciphertext, "PW-sha256-aes256-cbc"), reason));
    EXPECT_TRUE(refused(stored(ciphertext, "PW-"), reason));
    // With the nonce of a drop after it.
    EXPECT_TRUE(refused(stored(stored(ciphertext, "PW-SHA512-AES256-CBC"), "1234"), reason));
}

TEST(ProtectionTest, BadIvIsRefused) {
    const string reason = "IV must be 16 bytes in hex";
    const auto scheme = string(sha256_scheme);
    const auto ciphertext = bytes(password_ciphertext);

    EXPECT_TRUE(refused(stored(ciphertext, scheme + "-IV:"), reason));
    EXPECT_TRUE(refused(stored(ciphertext, scheme + "-IV:000102030405060708090a0b0c0d0e"), reason));
    EXPECT_TRUE(
        refused(stored(ciphertext, scheme + "-IV:000102030405060708090a0b0c0d0e0z"), reason));
    EXPECT_TRUE(refused(stored(ciphertext, scheme + string(vector_option) + "00"), reason));
}

TEST(ProtectionTest, CiphertextMustBeWholeBlocks) {
    const string reason = "must be whole AES blocks";
    const auto ciphertext = bytes(password_ciphertext);

    EXPECT_TRUE(refused(stored("", sha256_scheme), reason));
    EXPECT_TRUE(refused(stored(ciphertext.substr(1), sha256_scheme), reason));
    EXPECT_TRUE(refused(stored(ciphertext + "x", argon2id_scheme), reason));
}
