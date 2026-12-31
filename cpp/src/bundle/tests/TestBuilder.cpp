#include <gtest/gtest.h>
#include <cstddef>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <variant>

#include "bundle/Builder.hpp"
#include "bundle/Bundle.hpp"
#include "bundle/EntryPath.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"
#include "storage/MemorySource.hpp"
#include "types/Constants.hpp"
#include "types/Converter.hpp"

using bundle::Builder;
using bundle::Bundle;
using bundle::EntryPath;
using std::get;
using std::get_if;
using std::invalid_argument;
using std::logic_error;
using std::make_shared;
using std::nullopt;
using std::out_of_range;
using std::runtime_error;
using std::size_t;
using std::string;
using std::to_string;
using storage::IDataSource;
using storage::Identifier;
using storage::MemorySource;
using types::Converter;
using types::Megabyte;

namespace {

constexpr size_t max_object_bytes = 1024;

// What the Python node names a bundle that holds nothing, and one that holds
// what add_files() adds, built by build_directory() with parts of
// max_object_bytes, then stored as applications/packaged.py stores those it
// ships.
constexpr auto empty_bundle =
    "sha256/ce6d4b1d05dd14d06e0ebdc9956eea714973e85fae9ad1bb0b6b1edd3e7c5b25";
constexpr auto files_bundle =
    "sha256/b6b590e4766397713db8fcf01ef070a49be6559f89ebf88d8f8d4b09ee223568";

constexpr auto hello = "hello";
constexpr auto hello_part =
    "sha256/2cf24dba5fb0a30e26e83b2ac5b9e29e1b161e5c1fa7425e73043362938b9824";

// 2,500 bytes that compress well.
string long_text() {
    constexpr size_t length = 2500;
    string text;

    while (text.size() < length) {
        text += "Libranet ";
    }

    return text.substr(0, length);
}

void add_text(Builder& builder, const string& path, const string& text) {
    builder.add(path, Converter::bytes_of(text));
}

// Files in no order: one of three parts, one of none, and one whose path is
// not ASCII, "música/😀.txt".
void add_files(Builder& builder) {
    add_text(builder, "m\u00fasica/\U0001F600.txt", hello);
    add_text(builder, "js/app.js", long_text());
    add_text(builder, "index.html", hello);
    add_text(builder, "empty", "");
}

// The content stored under identifier, once decompressed. Throws
// std::runtime_error when there is none.
string stored(const IDataSource& store, const Identifier& identifier) {
    const auto body = store.get(identifier);
    const auto content = body ? identifier.content_of(*body, Megabyte) : nullopt;

    if (!content) {
        throw runtime_error("Nothing is stored under " + identifier.to_string());
    }

    return Converter::text_of(*content);
}

// The file at path in the bundle stored under identifier. Throws
// std::out_of_range when there is none.
Bundle::File file_at(const IDataSource& store, const Identifier& identifier,
                     const string& path) {
    const auto bundle = Bundle::parse(stored(store, identifier));
    const auto& directory = get<Bundle::Directory>(bundle.contents());
    const auto& entry = directory.entries.at(EntryPath::parse(path));
    const auto* const file = entry ? get_if<Bundle::File>(&*entry) : nullptr;

    if (nullptr == file) {
        throw out_of_range("The bundle holds no file at " + path);
    }

    return *file;
}

// Whether a builder skips the file at path, giving reason among its why, and
// stores nothing of it.
bool skipped(const string& path, const string& reason) {
    const auto store = make_shared<MemorySource>();
    Builder builder(store, max_object_bytes);

    add_text(builder, path, hello);

    const auto found = builder.skipped_files().find(path);

    return found != builder.skipped_files().end()
           && found->second.find(reason) != string::npos
           && 0 == store->size()
           && builder.store_bundle().to_string() == empty_bundle;
}

} // namespace

TEST(BuilderTest, NamesWhatThePythonNodeDoes) {
    const auto store = make_shared<MemorySource>();
    Builder builder(store, max_object_bytes);

    EXPECT_EQ(builder.store_bundle().to_string(), empty_bundle);

    add_files(builder);

    EXPECT_EQ(builder.store_bundle().to_string(), files_bundle);
    EXPECT_TRUE(builder.skipped_files().empty());
}

TEST(BuilderTest, CutsAFileIntoParts) {
    const auto store = make_shared<MemorySource>();
    Builder builder(store, max_object_bytes);

    add_files(builder);

    const auto file = file_at(*store, builder.store_bundle(), "js/app.js");
    string text;

    for (const auto& part : file.parts()) {
        text += stored(*store, Identifier::parse(part));
    }

    EXPECT_EQ(text, long_text());
    EXPECT_EQ(file.sizes(), (Bundle::Sizes{1024, 1024, 452}));
    EXPECT_EQ(file.metadata().size, 2500);
}

TEST(BuilderTest, AnEmptyFileHasNoParts) {
    const auto store = make_shared<MemorySource>();
    Builder builder(store, max_object_bytes);

    add_files(builder);

    const auto file = file_at(*store, builder.store_bundle(), "empty");

    EXPECT_TRUE(file.parts().empty());
    EXPECT_EQ(file.sizes(), Bundle::Sizes());
    EXPECT_EQ(file.metadata().size, 0);
}

TEST(BuilderTest, CompressesOnlyWhatThatMakesSmaller) {
    const auto store = make_shared<MemorySource>();
    Builder builder(store, max_object_bytes);

    add_text(builder, "short", hello);

    EXPECT_EQ(store->get(Identifier::parse(hello_part)), Converter::bytes_of(hello));

    add_text(builder, "long", long_text());

    EXPECT_LT(store->size(), long_text().size());
}

// It is stored in another form than the builder would store it in.
TEST(BuilderTest, WhatIsHeldIsNotStoredAgain) {
    const auto store = make_shared<MemorySource>();
    const auto held = Converter::bytes_of("as it was put");
    Builder builder(store, max_object_bytes);

    store->put(Identifier::parse(hello_part), held);
    add_text(builder, "index.html", hello);

    EXPECT_EQ(store->get(Identifier::parse(hello_part)), held);
}

TEST(BuilderTest, AFileAddedAgainIsReplaced) {
    const auto store = make_shared<MemorySource>();
    Builder builder(store, max_object_bytes);

    add_text(builder, "index.html", "before");
    add_text(builder, "index.html", hello);

    const auto file = file_at(*store, builder.store_bundle(), "index.html");

    EXPECT_EQ(file.parts(), Bundle::CasPaths{hello_part});
}

TEST(BuilderTest, PathsABundleCannotHoldAreSkipped) {
    EXPECT_TRUE(skipped("", "must not be empty"));
    EXPECT_TRUE(skipped("/index.html", "start or end"));
    EXPECT_TRUE(skipped("js//app.js", "repeat"));
    EXPECT_TRUE(skipped("js/../app.js", "\"..\" segment"));
    EXPECT_TRUE(skipped(string("nul\0", 4), "NUL"));
    EXPECT_TRUE(skipped("\xFF.html", "not UTF-8"));
}

TEST(BuilderTest, HiddenFilesAreSkipped) {
    EXPECT_TRUE(skipped(".DS_Store", "Hidden"));
    EXPECT_TRUE(skipped("js/.DS_Store", "Hidden"));
    EXPECT_TRUE(skipped(".git/config", "Hidden"));
    EXPECT_FALSE(skipped("js/app.min.js", ""));
}

TEST(BuilderTest, ABundleTooLargeForOneObjectIsSplit) {
    constexpr size_t file_count = 20;
    const auto store = make_shared<MemorySource>();
    Builder builder(store, max_object_bytes);

    for (size_t number = 0; number < file_count; ++number) {
        add_text(builder, to_string(number), to_string(number));
    }

    const auto bundle = Bundle::parse(stored(*store, builder.store_bundle()));

    EXPECT_GT(get<Bundle::Directory>(bundle.contents()).extensions.size(), 1U);
}

TEST(BuilderTest, AFileTooLargeToListIsRefused) {
    constexpr size_t small_object_bytes = 64;
    Builder builder(make_shared<MemorySource>(), small_object_bytes);

    add_files(builder);

    EXPECT_THROW((void)builder.store_bundle(), logic_error);
}

TEST(BuilderTest, NeedsAStoreAndRoomForAPart) {
    EXPECT_THROW(Builder(nullptr, max_object_bytes), invalid_argument);
    EXPECT_THROW(Builder(make_shared<MemorySource>(), 0), invalid_argument);
}
