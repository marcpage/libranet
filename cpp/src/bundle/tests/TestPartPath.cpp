#include <gtest/gtest.h>
#include <cstddef>
#include <stdexcept>
#include <string>
#include <string_view>

#include "bundle/PartPath.hpp"
#include "crypto/IEncryptKey.hpp"
#include "storage/Identifier.hpp"
#include "storage/Zlib.hpp"
#include "types/Converter.hpp"

using bundle::PartPath;
using crypto::IEncryptKey;
using std::byte;
using std::invalid_argument;
using std::size_t;
using std::string;
using std::string_view;
using storage::Identifier;
using storage::Zlib;
using types::Converter;

namespace {

// Enough for a test's part to decompress to.
constexpr size_t enough = 1'024;

// Parts the Python node encrypted, with its PartWriter: one encrypted as it
// is, and one it compressed first; and the first again, with the IV its path
// names, which the Python node reads but does not write.
constexpr string_view part = "Libranet part";
constexpr string_view part_id =
    "sha256/21cbb1524905e47cc734e7e8ab1ebf63ea6ac07b59b9b07b89d5344960cff474";
constexpr string_view part_key =
    "3afe0bfa5fdff1803599686b07cad9f54fa1c642b5b68ccb871523ba01493318";
constexpr string_view part_ciphertext = "1c2c100849fb709a2e58866687edbeda";
constexpr string_view cipher = "AES256-CBC";

constexpr string_view compressed_path =
    "sha256/e043173f476d455119a9a04e3e83945deb04a8b9e404ababeed516fcd8f4a4a1/AES256-CBC/"
    "762845040f05fb5feddae16e7ca992ea10bc7000dd0fdf3b96ac53aeb4595422";
constexpr string_view compressed_ciphertext =
    "11bc78e261812ea77fb147b8d70e6e1bd730d96361edf4d6fca5d75bdb6cc984";
constexpr size_t compressed_part_size = 180;

constexpr string_view vector_path =
    "sha256/2a96d761f1b2ac17b45bf1f9523a7a15f3c3c03f2ed8daa3a6acafb06d09f0df/AES256-CBC-IV:"
    "000102030405060708090a0b0c0d0e0f/"
    "3afe0bfa5fdff1803599686b07cad9f54fa1c642b5b68ccb871523ba01493318";
constexpr string_view vector_ciphertext = "3cf5891475cf5ac9c01bf81959dd338f";

// The path that names the part's ciphertext, with named_cipher and key after
// it.
string path_with(string_view named_cipher, string_view key = part_key) {
    return string(part_id) + "/" + string(named_cipher) + "/" + string(key);
}

// The bytes that lowercase hex names.
PartPath::Data bytes(string_view hex) {
    constexpr size_t digits_per_byte = 2;
    PartPath::Data data;

    for (size_t start = 0; start < hex.size(); start += digits_per_byte) {
        data.push_back(
            static_cast<byte>(Converter::parse_hex(hex.substr(start, digits_per_byte))));
    }

    return data;
}

// The part, as text, that path names and ciphertext, in hex, holds.
string opened(string_view path, string_view ciphertext) {
    return Converter::text_of(PartPath::parse(path).open(bytes(ciphertext), enough));
}

// What encrypts to a part named with part_key, whatever it is.
PartPath::Data encrypted(string_view plaintext) {
    const auto key = IEncryptKey::Aes(bytes(part_key), IEncryptKey::AesMode::Cbc,
                                      IEncryptKey::AesPadding::Pkcs7);

    return key->encrypt(plaintext, {});
}

// text as a zlib stream, in text.
string zlib_of(string_view text) {
    return Converter::text_of(Zlib::compress(Converter::bytes_of(text), Zlib::max_level));
}

// Why PartPath::parse() turns down text as invalid, or nothing if it does
// not.
string refusal(string_view text) {
    try {
        (void)PartPath::parse(text);
    } catch (const invalid_argument& error) {
        return error.what();
    }

    return "";
}

// Whether PartPath::parse() turns down text, giving reason among its why, and
// not showing the key.
bool refused(string_view text, const string& reason) {
    const auto why = refusal(text);

    return why.find(reason) != string::npos
           && string::npos == why.find(part_key.substr(0, part_key.size() / 2));
}

// Whether opening ciphertext as the part's path names it is refused, giving
// reason among its why, and naming the part but not its key.
bool not_opened(const PartPath::Data& ciphertext, const string& reason,
                size_t limit = enough) {
    try {
        (void)PartPath::parse(path_with(cipher)).open(ciphertext, limit);
    } catch (const invalid_argument& error) {
        const string why = error.what();

        return why.find(reason) != string::npos && why.find(part_id) != string::npos
               && string::npos == why.find(part_key);
    }

    return false;
}

} // namespace

TEST(PartPathTest, NamesTheCiphertext) {
    const auto path = PartPath::parse(path_with(cipher));

    EXPECT_EQ(path.identifier().to_string(), part_id);
    EXPECT_EQ(path.identifier().hash(), Identifier::of(bytes(part_ciphertext)).hash());
    EXPECT_EQ(path.to_string(), path_with(cipher));
}

// The Python node encrypts each to the same ciphertext.
TEST(PartPathTest, EncryptsAsThePythonNodeDoes) {
    const auto compressed = PartPath::parse(compressed_path);
    const auto as_it_is = PartPath::encrypt(Converter::bytes_of(part));
    const auto smaller = PartPath::encrypt(
        compressed.open(bytes(compressed_ciphertext), compressed_part_size));

    EXPECT_EQ(as_it_is.path.to_string(), path_with(cipher));
    EXPECT_EQ(as_it_is.ciphertext, bytes(part_ciphertext));
    EXPECT_EQ(smaller.path.to_string(), compressed_path);
    EXPECT_EQ(smaller.ciphertext, bytes(compressed_ciphertext));
}

TEST(PartPathTest, MayNameAnIv) {
    EXPECT_EQ(PartPath::parse(vector_path).to_string(), vector_path);
}

// It is what is used when none is named (BundleSpecification §7.1).
TEST(PartPathTest, IvOfZerosIsLeftOut) {
    const auto path = PartPath::parse(path_with("AES256-CBC-IV:00000000000000000000000000000000"));

    EXPECT_EQ(path.to_string(), path_with(cipher));
}

TEST(PartPathTest, HexIsReadInEitherCase) {
    const auto path = PartPath::parse(
        "sha256/2A96D761F1B2AC17B45BF1F9523A7A15F3C3C03F2ED8DAA3A6ACAFB06D09F0DF/AES256-CBC-IV:"
        "000102030405060708090A0B0C0D0E0F/"
        "3AFE0BFA5FDFF1803599686B07CAD9F54FA1C642B5B68CCB871523BA01493318");

    EXPECT_EQ(path.to_string(), vector_path);
}

// Whether or not the IV it names can be read, so that a path meant to name
// one is refused, rather than taken for another.
TEST(PartPathTest, CipherIsToldFromOtherSegments) {
    EXPECT_TRUE(PartPath::is_cipher(cipher));
    EXPECT_TRUE(PartPath::is_cipher("AES256-CBC-IV:000102030405060708090a0b0c0d0e0f"));
    EXPECT_TRUE(PartPath::is_cipher("AES256-CBC-IV:00"));

    for (const string_view segment : {
             "",
             "AES256",
             "AES256-CBCX",
             "AES256-CBC-",
             "AES256-CBC-iv:00",
             "aes256-cbc",
             "DES-CBC",
             "/AES256-CBC",
         }) {
        EXPECT_FALSE(PartPath::is_cipher(segment)) << segment;
    }
}

TEST(PartPathTest, OtherNumbersOfSegmentsAreRefused) {
    const string reason = "algorithm, hash, cipher, and key";
    const auto path = path_with(cipher);

    EXPECT_TRUE(refused("", reason));
    EXPECT_TRUE(refused(part_id, reason));
    EXPECT_TRUE(refused(path.substr(0, path.rfind('/')), reason));
    EXPECT_TRUE(refused("/" + path, reason));
    EXPECT_TRUE(refused(path + "/", reason));
    EXPECT_TRUE(refused(path + "/extra", reason));
}

TEST(PartPathTest, BadIdentifierIsRefused) {
    const auto path = path_with(cipher);
    const auto hash = path.find('/');

    EXPECT_TRUE(refused("blake3" + path.substr(hash), "unsupported algorithm"));
    EXPECT_TRUE(refused(path.substr(hash), "unsupported algorithm"));
    EXPECT_TRUE(refused("sha256/zz" + path.substr(part_id.size()), "hash is not hex"));
}

TEST(PartPathTest, OtherCiphersAreRefused) {
    const string reason = "cipher must be AES256-CBC";

    EXPECT_TRUE(refused(path_with(""), reason));
    EXPECT_TRUE(refused(path_with("DES-CBC"), reason));
    EXPECT_TRUE(refused(path_with("aes256-cbc"), reason));
    EXPECT_TRUE(refused(path_with("AES256-CBC-"), reason));
    EXPECT_TRUE(refused(path_with("AES256-CBC-iv:000102030405060708090a0b0c0d0e0f"), reason));
    EXPECT_TRUE(refused(path_with(part_key, "AES256-CBC"), reason));
}

TEST(PartPathTest, BadIvIsRefused) {
    const string reason = "IV must be 16 bytes in hex";

    EXPECT_TRUE(refused(path_with("AES256-CBC-IV:"), reason));
    EXPECT_TRUE(refused(path_with("AES256-CBC-IV:00"), reason));
    EXPECT_TRUE(refused(path_with("AES256-CBC-IV:000102030405060708090a0b0c0d0e0f00"), reason));
    EXPECT_TRUE(refused(path_with("AES256-CBC-IV:000102030405060708090a0b0c0d0e0z"), reason));
}

TEST(PartPathTest, BadKeyIsRefused) {
    const string reason = "key must be 32 bytes in hex";
    const auto shorter = string(part_key.substr(0, part_key.size() - 1));

    EXPECT_TRUE(refused(path_with(cipher, ""), reason));
    EXPECT_TRUE(refused(path_with(cipher, shorter), reason));
    EXPECT_TRUE(refused(path_with(cipher, shorter + "z"), reason));
    EXPECT_TRUE(refused(path_with(cipher, shorter + "800"), reason));
}

TEST(PartPathTest, OpensAPart) {
    EXPECT_EQ(opened(path_with(cipher), part_ciphertext), part);
}

TEST(PartPathTest, OpensAPartWithTheIvItNames) {
    EXPECT_EQ(opened(vector_path, vector_ciphertext), part);
}

TEST(PartPathTest, OpensACompressedPart) {
    string expected;

    while (expected.size() < compressed_part_size) {
        expected += "Libranet ";
    }

    EXPECT_EQ(opened(compressed_path, compressed_ciphertext), expected);
}

TEST(PartPathTest, PartIsDecompressedOnlyWithinTheLimit) {
    const auto path = PartPath::parse(compressed_path);
    const auto ciphertext = bytes(compressed_ciphertext);

    EXPECT_EQ(path.open(ciphertext, compressed_part_size).size(), 180);
    EXPECT_THROW((void)path.open(ciphertext, compressed_part_size - 1), invalid_argument);
}

TEST(PartPathTest, WhatDoesNotDecryptIsRefused) {
    const string reason = "does not decrypt under its key";
    auto cut = bytes(part_ciphertext);

    cut.pop_back();

    EXPECT_TRUE(not_opened({}, reason));
    EXPECT_TRUE(not_opened(cut, reason));
    // Encrypted under another key.
    EXPECT_TRUE(not_opened(bytes(compressed_ciphertext), reason));
}

TEST(PartPathTest, WhatTheKeyDoesNotNameIsRefused) {
    const string reason = "does not hold what its key names";

    EXPECT_TRUE(not_opened(encrypted("neither the part nor a stream of it"), reason));
    EXPECT_TRUE(not_opened(encrypted(zlib_of("another part")), reason));
    EXPECT_TRUE(not_opened(encrypted(zlib_of(part) + "more"), reason));
    EXPECT_TRUE(not_opened(encrypted(zlib_of(part)), "over 12 bytes", part.size() - 1));
}

TEST(PartPathTest, KeysAreLeftOutOfText) {
    const string shown = "<key>";
    const auto path = path_with(cipher);
    const auto hidden = path_with(cipher, shown);
    const string with_iv = "AES256-CBC-IV:000102030405060708090a0b0c0d0e0f";

    EXPECT_EQ(PartPath::without_keys("/data/" + path), "/data/" + hidden);
    EXPECT_EQ(PartPath::without_keys("/data/" + path + "/a/film.mp4"),
              "/data/" + hidden + "/a/film.mp4");
    EXPECT_EQ(PartPath::without_keys(path + "?a=1"), hidden + "?a=1");
    EXPECT_EQ(PartPath::without_keys(path + " and " + path + "/"), hidden + " and " + hidden + "/");
    EXPECT_EQ(PartPath::without_keys(path_with(with_iv) + "/film.mp4"),
              path_with(with_iv, shown) + "/film.mp4");
}

// A path written wrong may still have a key that reads what it names.
TEST(PartPathTest, KeysOfPathsNotReadAreLeftOutOfText) {
    for (const string_view named : {"aes256-cbc", "AES256-CBC-IV:", "AES256-CBC-iv:00"}) {
        EXPECT_EQ(PartPath::without_keys(path_with(named)), path_with(named, "<key>"));
    }

    EXPECT_EQ(PartPath::without_keys(path_with(cipher, part_key.substr(1))),
              path_with(cipher, "<key>"));
    EXPECT_EQ(PartPath::without_keys(path_with("AES256-CBC/AES256-CBC")),
              path_with("AES256-CBC/<key>", "<key>"));
}

TEST(PartPathTest, TextWithNoKeyIsUnchanged) {
    for (const string_view text : {
             "",
             "/data/seek",
             "/data/sha256/aa/docs/film.mp4",
             "/data/sha256/aa/AES256-CBC",
             "/data/sha256/aa/AES256-CBC/",
             "/data/sha256/aa/AES256-CBC//film.mp4",
             "/data/sha256/aa/AES256-CBC-IV:00",
             "/data/sha256/aa/AES256-CBCX/film.mp4",
         }) {
        EXPECT_EQ(PartPath::without_keys(text), text);
    }
}
