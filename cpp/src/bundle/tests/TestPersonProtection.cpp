#include <gtest/gtest.h>
#include <algorithm>
#include <cstddef>
#include <stdexcept>
#include <string>
#include <string_view>

#include "bundle/PersonProtection.hpp"
#include "crypto/IEncryptKey.hpp"
#include "crypto/IMultiKey.hpp"
#include "storage/Zlib.hpp"
#include "types/Converter.hpp"

using bundle::PersonProtection;
using crypto::IEncryptKey;
using crypto::IMultiKey;
using std::invalid_argument;
using std::size_t;
using std::string;
using std::string_view;
using std::transform;
using storage::Zlib;
using types::Converter;

namespace {

// Enough for a test's content to decompress to.
constexpr size_t enough = 1'024;

constexpr size_t aes_key_size = IEncryptKey::aes_256_key_size;
constexpr size_t block_size = IEncryptKey::aes_block_size;

constexpr string_view scheme = "PK-RSAOAEP256-AES256-CBC";
constexpr string_view descriptor_start = "PK-RSAOAEP256-AES256-CBC-KEY:";

// A person's key, made for these tests alone, and what the Python node made of
// content with its public half.
constexpr string_view person_pem =
    "-----BEGIN PRIVATE KEY-----\n"
    "MIIEvgIBADANBgkqhkiG9w0BAQEFAASCBKgwggSkAgEAAoIBAQCn2THWp4kaiJ8t\n"
    "PNNkIb5sF80DWVseOqbucP0pBeDyzxH7LjjiRV7htXpP54ALy1zqbmAm0sfx2q7B\n"
    "OeN/P+z/Y9ZcJxFSKx6OcrtrV2AS0Z5kmR3b4PW2YwiPnVTP61lUg45frgC21EQ8\n"
    "jI3yC8H4zf+ejBxnT/RsdgFb9s3HGlMgE2LboO0dMjfrnZJvmnYh4VVrfv/MEN1M\n"
    "HlBbKNbwDD4RArsTJOyP5CgXyu770w6e7PY5Dh9DsfKwtRPCCiTbBQlr2uG0OTMq\n"
    "OEft7bZt8Dnqmw29254bThGp1T73a0ekH/3FShYmhuB9/d4Xw6p5HjYfsYsFrtv2\n"
    "3puIQb7VAgMBAAECggEASkR6HuaGba0h8VxGlLmxjhaB6gdxn9CH6F0qRyqIvCcP\n"
    "Z7quBMB5GRm5gv2F1LIo7Lnl5YfCXKtMQ8cfeECK1v4P7TqEGX1mydTORNKmee0y\n"
    "ToTJh27kic0MDq+oxU73ecO0DXXqbvtBLiFq9TxqmXJctoR8VOI13n/gXha4Om4d\n"
    "AR4Ye1QTUSHbIETXdg1KA+68uxcLY/oZn6+kYPOlitvWWcuvlgHwA0/ktYLVKOzP\n"
    "0S7pcMDvFed2ettVFaOY3mU6z4pFmiqMECVLoL2DC/y6A1jj0C2XvSbpJ5Vv8+oF\n"
    "F922D5zJYs+joRfOMHRRihZxIjrtjmTp5FfVAf6dyQKBgQDmRKMV2/AVUMjBprO2\n"
    "gxifpyD950AWILv37i0Md8wWMBOAeJGh7hiCDT2g78l4Dxn2pXw12p7onQVFIMx1\n"
    "8WxB5wZ7CSNcYRsxq4azvTdWKXLjEpQE4bnXQ0g46QE+kpngkbf1SqWynzzFYFgV\n"
    "vWv6INemY92ANO+b3hbUDD9OswKBgQC6muUVa+tnTIi2Jh79UmVE6NCLaQWGd3Yu\n"
    "iXRK7YO3Wiudmvdhaj+DcqMRLnjVXvFFDRpsgQUeHnNcqGHPeUg/oa3tLQyvZV9i\n"
    "q2fCbpsLu7CdBwDPL0f33nq2LXr25oEgtlI6Zk/pa6FpsqwptTuvlP8Byb2w7sbE\n"
    "/EAGZUoAVwKBgCHbTa9VG0PHEP2IKTxYojI3PJ6Ydc/LGFgn6O/AXX2VrAhjseYB\n"
    "QBE/KSSUnSbN8Z9WTaENd/fzvmafn/BnguddtJI6kbxverQe6DtdQtmkVoQUozbk\n"
    "iZKhDelwOQKeQ4nFYyrpwts0lpbex5TKuSmZ0ptga50CK4jbarfa5SQJAoGBAICd\n"
    "0HXSW39ohfYeElACIaC8YzkjmtZSspdi0E/wo0+WC+fmbsmrBLniIrjt8gUHGn7A\n"
    "iEzvJIrc7CCaQkhRTNXm501JNqwR0AvfHnYp7B3LMPEaaZlj+lPC+Ytlj5Jrz+av\n"
    "I7/y0vOM5sVGjFl2+/uKU7V0ypUQDtqpDqwZ1kajAoGBAJpVd7+T46ShYHzHCYtb\n"
    "VsbE9xDhVicqxYtWdRuog9b88fcqXnF3XZqmRSxsHnPNyJfVhxP0QLcXl209uGua\n"
    "71dl3zRWefAzaxJc+PcKBzSYzkkCkxmjzp8EbTE+0y7GJAHkknLpa8l5UOQCvcWR\n"
    "9m9Yaan1Ck0lzs4Y4l+nNny8\n"
    "-----END PRIVATE KEY-----\n";
constexpr string_view content = R"({"subject":"hello","body":"a message for one person"})";
constexpr string_view ciphertext =
    "2772cea22ba785616453d5fa47c419ba7f5ac2fa42244fbeaeb8017afd2f63df10a42d110b22d5ed"
    "db54a99b1ba1ee422103ac1c04f86cb3faf0ec9eed37b21f";
constexpr string_view wrapped_key =
    "1183d6b05f47cd18545cf7103171985206b8acec787e2d3723129de3dcd118a07f080b43c60faea2"
    "01dfa038c6a603572870e119f6f537ba0fe6f79ba97aac9c332e52218b3d6e5b14a390399569a05e"
    "240afa112bf314ad57f9f742fd5e0b492154362ab7d2f741787ed1c0e4258d805f7fc314a910ae06"
    "947e980093d7fe6d603c998fce7b081f5e8875945c643317f45a34882696d704009fd0b79fa43634"
    "8da39c9c7eeb7f80282e5db52146c4dc19e16a6add6b654c67792894143185ef1a9bade7a47ef346"
    "8b8b8895b5888446d7c5e4291949a5b83525d60ae25394686aa27ea8c9116cd357c19474e3b3ce68"
    "c28fc94b5041c45cd4fee25939d23095";

IEncryptKey::Ptr person_key() {
    return IMultiKey::from_pem(person_pem)->RsaOaepSha256();
}

// All that anyone but the person has of their key.
IEncryptKey::Ptr public_key() {
    return IMultiKey::from_pem(IMultiKey::from_pem(person_pem)->public_pem())->RsaOaepSha256();
}

// The bytes that hex names, as text.
string bytes(string_view hex) {
    return Converter::text_of(Converter::bytes_of_hex(hex));
}

// encrypted with descriptor after it, as it is stored.
string stored(const string& encrypted, const string& descriptor) {
    return encrypted + '\0' + descriptor;
}

string python_block() {
    return stored(bytes(ciphertext), string(descriptor_start) + string(wrapped_key));
}

// key as a descriptor for the person carries it.
string carrying(const string& key) {
    return string(descriptor_start) + Converter::hex_of(public_key()->encrypt(key, {}));
}

// What plaintext is stored as for the person, whatever it is.
string encrypted(const string& plaintext,
                 IEncryptKey::AesPadding padding = IEncryptKey::AesPadding::Pkcs7) {
    const string key(aes_key_size, 'k');
    const auto cipher =
        IEncryptKey::Aes(Converter::bytes_of(key), IEncryptKey::AesMode::Cbc, padding);

    return stored(Converter::text_of(cipher->encrypt(plaintext, {})), carrying(key));
}

string opened(string_view data) {
    return PersonProtection::parse(data).open(*person_key(), enough);
}

// Whether PersonProtection::parse() turns down data, giving reason among its
// why.
bool refused(string_view data, const string& reason) {
    try {
        (void)PersonProtection::parse(data);
    } catch (const invalid_argument& error) {
        return string(error.what()).find(reason) != string::npos;
    }

    return false;
}

// Whether the person's own key does not open data, giving reason among its
// why.
bool not_opened(string_view data, const string& reason, size_t limit = enough) {
    const auto protection = PersonProtection::parse(data);

    try {
        (void)protection.open(*person_key(), limit);
    } catch (const invalid_argument& error) {
        return string(error.what()).find(reason) != string::npos;
    }

    return false;
}

} // namespace

TEST(PersonProtectionTest, OpensWhatThePythonNodeEncrypted) {
    EXPECT_EQ(opened(python_block()), content);
}

TEST(PersonProtectionTest, OpensWhatItEncrypted) {
    EXPECT_EQ(opened(PersonProtection::protect(content, *public_key())), content);
}

TEST(PersonProtectionTest, AnyBytesAreEncrypted) {
    const string binary("\xff\0PK-\0\x80", 7);

    EXPECT_EQ(opened(PersonProtection::protect(binary, *public_key())), binary);
    EXPECT_EQ(opened(PersonProtection::protect("", *public_key())), "");
}

TEST(PersonProtectionTest, IsWrittenAsItsSpecificationGivesIt) {
    const auto data = PersonProtection::protect(content, *public_key());
    const auto end = data.rfind('\0');

    ASSERT_NE(end, string::npos);
    ASSERT_EQ(data.substr(end + 1, descriptor_start.size()), descriptor_start);

    const auto hex = data.substr(end + 1 + descriptor_start.size());
    const auto key = person_key()->decrypt(Converter::bytes_of_hex(hex), {});

    EXPECT_EQ(hex.size(), wrapped_key.size());
    EXPECT_EQ(hex, Converter::lower_case(hex));
    ASSERT_EQ(key.size(), aes_key_size);

    const auto cipher = IEncryptKey::Aes(Converter::bytes_of(key), IEncryptKey::AesMode::Cbc,
                                         IEncryptKey::AesPadding::Pkcs7);
    const auto compressed = Zlib::compress(Converter::bytes_of(content), Zlib::max_level);

    EXPECT_EQ(cipher->decrypt(Converter::bytes_of(data.substr(0, end)), {}),
              Converter::text_of(compressed));
}

TEST(PersonProtectionTest, SameContentIsNeverEncryptedTheSame) {
    const auto first = PersonProtection::protect(content, *public_key());
    const auto second = PersonProtection::protect(content, *public_key());

    EXPECT_NE(first.substr(0, first.rfind('\0')), second.substr(0, second.rfind('\0')));
}

TEST(PersonProtectionTest, KeyTooSmallForAPersonIsRefused) {
    constexpr size_t small_bits = 1'024;
    const auto small = IMultiKey::Rsa(small_bits)->RsaOaepSha256();

    EXPECT_THROW((void)PersonProtection::protect(content, *small), invalid_argument);
}

TEST(PersonProtectionTest, AnotherPersonsKeyIsWrong) {
    constexpr size_t same_bits = 2'048;
    constexpr size_t more_bits = 3'072;
    const auto protection = PersonProtection::parse(python_block());

    EXPECT_THROW((void)protection.open(*IMultiKey::Rsa(same_bits)->RsaOaepSha256(), enough),
                 PersonProtection::WrongKey);
    EXPECT_THROW((void)protection.open(*IMultiKey::Rsa(more_bits)->RsaOaepSha256(), enough),
                 PersonProtection::WrongKey);
}

TEST(PersonProtectionTest, NonceOfADropIsStripped) {
    EXPECT_EQ(opened(python_block() + '\0' + "1234"), content);
    EXPECT_EQ(opened(python_block() + '\0'), content);
}

TEST(PersonProtectionTest, CarriedKeyIsReadInEitherCase) {
    string upper_case(wrapped_key);

    transform(upper_case.begin(), upper_case.end(), upper_case.begin(), [](char digit) {
        return digit >= 'a' ? static_cast<char>(digit - 'a' + 'A') : digit;
    });

    EXPECT_EQ(opened(stored(bytes(ciphertext), string(descriptor_start) + upper_case)), content);
}

TEST(PersonProtectionTest, WhatIsNotForAPersonIsRefused) {
    const string reason = "must end in a NUL and a descriptor";

    EXPECT_TRUE(refused("", reason));
    EXPECT_TRUE(refused("no NUL at all", reason));
    EXPECT_TRUE(refused(string(descriptor_start) + "ab", reason));
    EXPECT_TRUE(refused(stored("ciphertext", "not a descriptor"), reason));
    EXPECT_TRUE(refused(stored(bytes(ciphertext), "PW-SHA256-AES256-CBC"), reason));
}

TEST(PersonProtectionTest, UnknownSchemeIsRefused) {
    const string reason = "must be PK-RSAOAEP256-AES256-CBC";
    const auto block = bytes(ciphertext);

    EXPECT_TRUE(refused(stored(block, "PK-RSAOAEP512-AES256-CBC-KEY:abcd"), reason));
    EXPECT_TRUE(refused(stored(block, "PK-RSAOAEP256-AES256-GCM-KEY:abcd"), reason));
    EXPECT_TRUE(refused(stored(block, "PK-\xff"), reason));
    EXPECT_TRUE(refused(stored(block, string(scheme)), reason));
    EXPECT_TRUE(refused(stored(block, string(scheme) + "-IV:00"), reason));
}

TEST(PersonProtectionTest, CarriedKeyMustBeHex) {
    const auto block = bytes(ciphertext);

    EXPECT_TRUE(refused(stored(block, string(descriptor_start) + "not hex"), "in hex"));
    EXPECT_TRUE(refused(stored(block, string(descriptor_start) + "abc"), "in hex"));
    EXPECT_TRUE(refused(stored(block, string(descriptor_start) + "ab-KEY:cd"), "in hex"));
    EXPECT_TRUE(refused(stored(block, string(descriptor_start)), "in hex"));
}

TEST(PersonProtectionTest, CiphertextMustBeWholeBlocks) {
    const auto descriptor = string(descriptor_start) + "abcd";

    for (const auto size : {size_t{0}, block_size - 1, block_size + 1}) {
        EXPECT_TRUE(refused(stored(string(size, 'a'), descriptor), "whole AES blocks"));
    }
}

TEST(PersonProtectionTest, CarriedKeyMustBeAnAes256Key) {
    const auto short_key = carrying(string(IEncryptKey::aes_128_key_size, 'k'));

    EXPECT_TRUE(not_opened(stored(bytes(ciphertext), short_key), "16 bytes, not 32"));
}

TEST(PersonProtectionTest, CiphertextMustDecryptUnderItsKey) {
    // Its last byte, 0, is no PKCS#7 padding.
    const auto unpadded = encrypted(string(block_size, '\0'), IEncryptKey::AesPadding::None);

    EXPECT_TRUE(not_opened(unpadded, "does not decrypt"));
}

// Unlike what is protected by a password, which may be JSON as it is.
TEST(PersonProtectionTest, WhatIsEncryptedMustBeCompressed) {
    EXPECT_TRUE(not_opened(encrypted(string(content)), "no zlib stream"));
}

TEST(PersonProtectionTest, OpensOnlyWithinTheLimit) {
    const auto protection = PersonProtection::parse(python_block());

    EXPECT_EQ(protection.open(*person_key(), content.size()), content);
    EXPECT_TRUE(not_opened(python_block(), "over 52 bytes", content.size() - 1));
}
