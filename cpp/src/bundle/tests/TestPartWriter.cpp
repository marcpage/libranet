#include <gtest/gtest.h>
#include <cstddef>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

#include "bundle/Bundle.hpp"
#include "bundle/PartPath.hpp"
#include "bundle/PartWriter.hpp"
#include "crypto/IEncryptKey.hpp"
#include "http/tests/Fixtures.hpp"
#include "io/IReader.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"
#include "storage/MemorySource.hpp"
#include "storage/Zlib.hpp"
#include "types/Converter.hpp"

using bundle::Bundle;
using bundle::PartPath;
using bundle::PartWriter;
using crypto::IEncryptKey;
using fixtures::StringReader;
using io::IReader;
using std::byte;
using std::invalid_argument;
using std::logic_error;
using std::make_shared;
using std::nullopt;
using std::optional;
using std::runtime_error;
using std::size_t;
using std::string;
using std::string_view;
using storage::Identifier;
using storage::MemorySource;
using storage::Zlib;
using types::Converter;

namespace {

constexpr size_t max_object_bytes = 1024;

constexpr string_view hello = "hello";
constexpr auto hello_hash = "2cf24dba5fb0a30e26e83b2ac5b9e29e1b161e5c1fa7425e73043362938b9824";
constexpr auto hello_part =
    "sha256/2cf24dba5fb0a30e26e83b2ac5b9e29e1b161e5c1fa7425e73043362938b9824";
constexpr auto hello_encrypted_part =
    "sha256/a390b541f48af1ef2d54056ce85347290d5488f90513cb9547140fa24c7c9b12/AES256-CBC/"
    "2cf24dba5fb0a30e26e83b2ac5b9e29e1b161e5c1fa7425e73043362938b9824";
constexpr auto empty_hash = "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855";

// size bytes that compress well.
string text_of(size_t size) {
    string text;

    while (text.size() < size) {
        text += "Libranet ";
    }

    return text.substr(0, size);
}

// The content stored under identifier, once decompressed, or nothing when
// there is none.
string stored(const MemorySource& store, const Identifier& identifier) {
    const auto body = store.get(identifier);
    const auto content = body ? identifier.content_of(*body, max_object_bytes) : nullopt;

    return content ? Converter::text_of(*content) : "";
}

string hash_of(const Bundle::File& file) {
    const auto& whole_hash = file.metadata().whole_hash;

    return whole_hash ? whole_hash->algorithm + "/" + whole_hash->hash : "";
}

// Gives some bytes, and then cannot be read.
class BrokenReader final : public IReader {
public:
    [[nodiscard]] optional<size_t> read_some(byte* data, size_t size) override {
        if (m_was_read || 0 == size) {
            throw runtime_error("The disk is gone");
        }

        *data = byte{1};
        m_was_read = true;
        return 1;
    }

private:
    bool m_was_read = false;
};

} // namespace

// The reader gives a few bytes at a time, which decide nothing of the parts.
TEST(PartWriterTest, CutsWhatIsReadIntoParts) {
    constexpr size_t size = 2500;
    const auto store = make_shared<MemorySource>();
    const PartWriter writer(store, max_object_bytes);
    const auto text = text_of(size);
    StringReader reader(text);

    const auto file = writer.store_file(reader);

    EXPECT_EQ(file.parts(),
              (Bundle::CasPaths{
                  "sha256/c6221c1d43b68b5cc44e9f4b8b59bab0d75408702cc43d0f53c50acaf5de70cc",
                  "sha256/4567878d047194b2c725af596ab089e1823376d6128d61fd0d44279da68ce9ca",
                  "sha256/eb901e9f48fc90e176ea18166725058778a4bdecd95093453d97886a4e3a8de3"}));
    EXPECT_EQ(file.sizes(), (Bundle::Sizes{1024, 1024, 452}));
    EXPECT_EQ(file.metadata().size, size);
    EXPECT_EQ(hash_of(file),
              "sha256/7f957ef8c19b17f1a7621a1178a034e409fb15abf06185d1e83fe0b537754bd6");
    EXPECT_EQ(file.metadata().content_type, nullopt);
}

TEST(PartWriterTest, StoresTheBytesOfEachPart) {
    const auto store = make_shared<MemorySource>();
    const PartWriter writer(store, max_object_bytes);
    const auto text = text_of(max_object_bytes + hello.size());
    StringReader reader(text);
    const auto file = writer.store_file(reader);
    string read_back;

    for (const auto& part : file.parts()) {
        read_back += stored(*store, Identifier::parse(part));
    }

    EXPECT_EQ(read_back, text);
}

TEST(PartWriterTest, BytesAtHandAreCutAsThoseReadAre) {
    constexpr size_t size = 2500;
    const PartWriter writer(make_shared<MemorySource>(), max_object_bytes);
    const auto text = text_of(size);
    StringReader reader(text);

    const auto from_bytes = writer.store_file(Converter::bytes_of(text));
    const auto from_reader = writer.store_file(reader);

    EXPECT_EQ(from_bytes.parts().size(), 3U);
    EXPECT_EQ(from_bytes.to_json().to_string(), from_reader.to_json().to_string());
}

TEST(PartWriterTest, AFileThatFillsItsPartsHasNoEmptyOne) {
    const PartWriter writer(make_shared<MemorySource>(), max_object_bytes);
    StringReader one_part(text_of(max_object_bytes));
    StringReader two_parts(text_of(2 * max_object_bytes));

    EXPECT_EQ(writer.store_file(one_part).sizes(), Bundle::Sizes{max_object_bytes});
    EXPECT_EQ(writer.store_file(two_parts).sizes(),
              (Bundle::Sizes{max_object_bytes, max_object_bytes}));
}

TEST(PartWriterTest, AnEmptyFileHasNoParts) {
    const auto store = make_shared<MemorySource>();
    const PartWriter writer(store, max_object_bytes);
    StringReader reader("");

    const auto file = writer.store_file(reader);

    EXPECT_TRUE(file.parts().empty());
    EXPECT_EQ(file.sizes(), Bundle::Sizes());
    EXPECT_EQ(file.metadata().size, 0U);
    EXPECT_EQ(hash_of(file), string("sha256/") + empty_hash);
    EXPECT_TRUE(store->held().empty());
}

TEST(PartWriterTest, CompressesOnlyWhatThatMakesSmaller) {
    const auto store = make_shared<MemorySource>();
    const PartWriter writer(store, max_object_bytes);
    const auto text = text_of(max_object_bytes);
    const auto compressed = Zlib::compress(Converter::bytes_of(text), 9);

    EXPECT_EQ(writer.store(Converter::bytes_of(hello)).to_string(), hello_part);
    EXPECT_EQ(store->get(Identifier::parse(hello_part)), Converter::bytes_of(hello));
    EXPECT_EQ(store->get(writer.store(Converter::bytes_of(text))), compressed);
}

// It is held in another form than the writer would store it in.
TEST(PartWriterTest, WhatIsHeldIsNotStoredAgain) {
    const auto store = make_shared<MemorySource>();
    const auto held = Converter::bytes_of("as it was put");
    const PartWriter writer(store, max_object_bytes);
    StringReader reader{string(hello)};

    store->put(Identifier::parse(hello_part), held);

    const auto file = writer.store_file(reader);

    EXPECT_EQ(file.parts(), Bundle::CasPaths{hello_part});
    EXPECT_EQ(hash_of(file), string("sha256/") + hello_hash);
    EXPECT_EQ(store->get(Identifier::parse(hello_part)), held);
}

TEST(PartWriterTest, TryingToStoreWhatFitsStoresIt) {
    const auto store = make_shared<MemorySource>();
    const PartWriter writer(store, max_object_bytes);

    EXPECT_EQ(writer.try_store(Converter::bytes_of(hello)), Identifier::parse(hello_part));
    EXPECT_TRUE(store->has(Identifier::parse(hello_part)));
}

TEST(PartWriterTest, WhatFitsOnlyCompressedIsStored) {
    const auto store = make_shared<MemorySource>();
    const PartWriter writer(store, max_object_bytes);
    const auto text = text_of(2 * max_object_bytes);

    EXPECT_TRUE(store->has(writer.store(Converter::bytes_of(text))));
}

TEST(PartWriterTest, WhatDoesNotFitEvenCompressedIsRefused) {
    const auto store = make_shared<MemorySource>();
    const PartWriter writer(store, hello.size() - 1);

    EXPECT_THROW((void)writer.store(Converter::bytes_of(hello)), logic_error);
    EXPECT_EQ(writer.try_store(Converter::bytes_of(hello)), nullopt);
    EXPECT_TRUE(store->held().empty());
}

TEST(PartWriterTest, AFileThatCannotBeReadIsNoFile) {
    const PartWriter writer(make_shared<MemorySource>(), max_object_bytes);
    BrokenReader reader;

    EXPECT_THROW((void)writer.store_file(reader), runtime_error);
}

// Its parts are those the Python node's PartWriter makes of the same bytes.
TEST(PartWriterTest, EncryptsEachPartUnderItsOwnHash) {
    constexpr size_t size = 2500;
    const auto store = make_shared<MemorySource>();
    const PartWriter writer(store, max_object_bytes, PartWriter::PartEncryption::Encrypted);
    constexpr auto first =
        "sha256/ca540f120ecaa31fccc758af4315692b869bffd1de8bb4c2d7c1d0141ffe9cc7/AES256-CBC/"
        "b85a403a6899119957b09aaf01ded5480cd1445f8936ae6b4ad3d52f03ec85e2";
    constexpr auto last =
        "sha256/687dcb9c70902992bbcfb12052eeba7660e616041ae9816fe5b1016a3e358d38/AES256-CBC/"
        "163dacfd650ca3f9c2bd88b97baad4109eddd6326fd443311947df12b306aca0";

    const auto file = writer.store_file(Converter::bytes_of(text_of(size)));

    EXPECT_EQ(file.parts(), (Bundle::CasPaths{first, first, last}));
    EXPECT_EQ(file.sizes(), (Bundle::Sizes{1008, 1008, 484}));
    EXPECT_EQ(file.metadata().size, size);
    EXPECT_EQ(hash_of(file),
              "sha256/7f957ef8c19b17f1a7621a1178a034e409fb15abf06185d1e83fe0b537754bd6");
}

TEST(PartWriterTest, OnlyTheCiphertextOfAnEncryptedPartIsStored) {
    const auto store = make_shared<MemorySource>();
    const PartWriter writer(store, max_object_bytes, PartWriter::PartEncryption::Encrypted);

    const auto file = writer.store_file(Converter::bytes_of(hello));
    const auto part = PartPath::parse(hello_encrypted_part);
    const auto body = store->get(part.identifier()).value_or(PartWriter::Data());

    EXPECT_EQ(file.parts(), Bundle::CasPaths{hello_encrypted_part});
    EXPECT_EQ(store->held().size(), 1U);
    EXPECT_EQ(part.open(body, max_object_bytes), Converter::bytes_of(hello));
}

// Too short to compress, a part is a block short of what an object holds.
TEST(PartWriterTest, EncryptedPartsFitEvenWhenTheyDoNotCompress) {
    constexpr size_t small_object_bytes = 2 * IEncryptKey::aes_block_size;
    const auto store = make_shared<MemorySource>();
    const PartWriter writer(store, small_object_bytes, PartWriter::PartEncryption::Encrypted);

    const auto file = writer.store_file(Converter::bytes_of("0123456789abcdef"));
    const auto body = store->get(PartPath::parse(file.parts().at(0)).identifier());
    const auto stored_size = body ? body->size() : 0;

    EXPECT_EQ(file.sizes(), Bundle::Sizes{IEncryptKey::aes_block_size});
    EXPECT_EQ(stored_size, small_object_bytes);
}

TEST(PartWriterTest, AnEncryptedPartThatIsHeldIsNotStoredAgain) {
    const auto store = make_shared<MemorySource>();
    const auto held = Converter::bytes_of("as it was put");
    const PartWriter writer(store, max_object_bytes, PartWriter::PartEncryption::Encrypted);
    const auto identifier = PartPath::parse(hello_encrypted_part).identifier();

    store->put(identifier, held);

    EXPECT_EQ(writer.store_file(Converter::bytes_of(hello)).parts(),
              Bundle::CasPaths{hello_encrypted_part});
    EXPECT_EQ(store->get(identifier), held);
}

TEST(PartWriterTest, WhatIsNotAPartIsStoredAsItIs) {
    const auto store = make_shared<MemorySource>();
    const PartWriter writer(store, max_object_bytes, PartWriter::PartEncryption::Encrypted);

    EXPECT_EQ(writer.store(Converter::bytes_of(hello)).to_string(), hello_part);
    EXPECT_EQ(store->get(Identifier::parse(hello_part)), Converter::bytes_of(hello));
}

TEST(PartWriterTest, KeepsOnlyPartsStoredAsItStoresThem) {
    const auto store = make_shared<MemorySource>();
    const PartWriter plain(store, max_object_bytes);
    const PartWriter encrypted(store, max_object_bytes, PartWriter::PartEncryption::Encrypted);

    EXPECT_TRUE(plain.matches_encryption_of({hello_part, hello_part}));
    EXPECT_FALSE(plain.matches_encryption_of({hello_part, hello_encrypted_part}));
    EXPECT_TRUE(encrypted.matches_encryption_of({hello_encrypted_part, hello_encrypted_part}));
    EXPECT_FALSE(encrypted.matches_encryption_of({hello_encrypted_part, hello_part}));
    EXPECT_TRUE(plain.matches_encryption_of({}));
    EXPECT_TRUE(encrypted.matches_encryption_of({}));
}

TEST(PartWriterTest, DoesNotKeepPartsTheNodeCannotRead) {
    const auto store = make_shared<MemorySource>();
    const PartWriter plain(store, max_object_bytes);
    const PartWriter encrypted(store, max_object_bytes, PartWriter::PartEncryption::Encrypted);

    EXPECT_FALSE(plain.matches_encryption_of({"md5/00"}));
    EXPECT_FALSE(encrypted.matches_encryption_of({string(hello_part) + "/DES-CBC/00"}));
}

TEST(PartWriterTest, EncryptingNeedsRoomForMoreThanABlock) {
    const auto store = make_shared<MemorySource>();
    constexpr auto encrypted = PartWriter::PartEncryption::Encrypted;

    EXPECT_THROW(PartWriter(store, IEncryptKey::aes_block_size, encrypted), invalid_argument);
    EXPECT_NO_THROW(PartWriter(store, IEncryptKey::aes_block_size + 1, encrypted));
}

TEST(PartWriterTest, NeedsAStoreAndRoomForAPart) {
    EXPECT_THROW(PartWriter(nullptr, max_object_bytes), invalid_argument);
    EXPECT_THROW(PartWriter(make_shared<MemorySource>(), 0), invalid_argument);
}
