#include <gtest/gtest.h>
#include <algorithm>
#include <cstddef>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

#include "bundle/Bundle.hpp"
#include "bundle/Layers.hpp"
#include "bundle/Reader.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"
#include "storage/MemorySource.hpp"
#include "storage/Zlib.hpp"
#include "types/Converter.hpp"

using bundle::Bundle;
using bundle::Layers;
using bundle::Reader;
using storage::IDataSource;
using storage::Identifier;
using storage::MemorySource;
using storage::Zlib;
using types::Converter;

namespace {

constexpr auto file_json = R"({"contents": ["sha256/aa", "sha256/bb"]})";

Identifier identifier_of(const std::string& text) {
    return Identifier::of(Converter::bytes_of(text));
}

// Stores text as it is, and names it.
Identifier put(const IDataSource& store, const std::string& text) {
    auto identifier = identifier_of(text);

    store.put(identifier, Converter::bytes_of(text));
    return identifier;
}

// Stores text compressed, and names it.
Identifier put_compressed(const IDataSource& store, const std::string& text) {
    auto identifier = identifier_of(text);

    store.put(identifier, Zlib::compress(Converter::bytes_of(text), Zlib::max_level));
    return identifier;
}

// A directory of one file, at path, that extends what extensions name.
std::string directory_json(const std::string& path, const std::vector<std::string>& extensions) {
    std::string names;

    for (const auto& extension : extensions) {
        names += (names.empty() ? "\"" : ", \"") + extension + "\"";
    }

    return R"({"contents": {")" + path + R"(": {"contents": []}}, "extensions": [)" + names + "]}";
}

// What the bundle holds. Throws std::bad_variant_access when some of it is
// missing.
Reader::ContentsPtr contents_of(Reader& reader, const Identifier& identifier) {
    return std::get<Reader::ContentsPtr>(reader.read(identifier));
}

// The paths of what the directory bundle holds.
std::vector<std::string> paths_in(Reader& reader, const Identifier& identifier) {
    const auto contents = contents_of(reader, identifier);
    std::vector<std::string> paths;

    for (const auto& [path, entry] : std::get<Layers::Entries>(*contents)) {
        paths.push_back(path.to_string());
    }

    return paths;
}

// Whether the bundle is a directory of one file, at path.
bool holds_only(Reader& reader, const Identifier& identifier, const std::string& path) {
    return paths_in(reader, identifier) == std::vector<std::string>{path};
}

// What is missing of the bundle, or nothing when it is all held.
std::vector<std::string> missing_from(Reader& reader, const Identifier& identifier) {
    const auto result = reader.read(identifier);
    const auto* const missing = std::get_if<Reader::Missing>(&result);
    std::vector<std::string> names;

    if (nullptr != missing) {
        std::transform(missing->begin(), missing->end(), std::back_inserter(names),
                       [](const auto& lacked) { return lacked.to_string(); });
    }

    return names;
}

// Why the bundle cannot be read, or nothing if it can.
std::string refusal(Reader& reader, const Identifier& identifier) {
    try {
        (void)reader.read(identifier);
    } catch (const std::invalid_argument& error) {
        return error.what();
    }

    return "";
}

// Why a bundle of text cannot be read, or nothing if it can.
std::string refusal_of(const std::string& text) {
    const auto store = std::make_shared<MemorySource>();
    Reader reader(store, {});

    return refusal(reader, put(*store, text));
}

bool contains(const std::string& text, const std::string& part) {
    return text.find(part) != std::string::npos;
}

} // namespace

TEST(ReaderTest, FileBundle) {
    const auto store = std::make_shared<MemorySource>();
    Reader reader(store, {});

    const auto contents = contents_of(reader, put(*store, file_json));

    EXPECT_EQ(std::get<Bundle::File>(*contents).parts(),
              (Bundle::CasPaths{"sha256/aa", "sha256/bb"}));
}

TEST(ReaderTest, BundleStoredCompressed) {
    const auto store = std::make_shared<MemorySource>();
    Reader reader(store, {});

    const auto contents = contents_of(reader, put_compressed(*store, file_json));

    EXPECT_TRUE(std::holds_alternative<Bundle::File>(*contents));
}

TEST(ReaderTest, DirectoryWithItsExtensions) {
    const auto store = std::make_shared<MemorySource>();
    Reader reader(store, {});
    const auto lowest = put_compressed(*store, directory_json("lowest", {}));
    const auto middle = put(*store, directory_json("middle", {lowest.to_string()}));
    const auto top = put(*store, directory_json("top", {middle.to_string()}));

    EXPECT_EQ(paths_in(reader, top), (std::vector<std::string>{"lowest", "middle", "top"}));
}

TEST(ReaderTest, PasswordProtectedBundleIsToldApart) {
    const auto store = std::make_shared<MemorySource>();
    Reader reader(store, {});
    const auto text = std::string("\xFF\0PW-SHA256-AES256-CBC", 22);

    const auto contents = contents_of(reader, put(*store, text));

    EXPECT_TRUE(std::holds_alternative<Bundle::PasswordProtected>(*contents));
}

TEST(ReaderTest, MissingBundleIsNamedUntilItIsStored) {
    const auto store = std::make_shared<MemorySource>();
    Reader reader(store, {});
    const auto identifier = identifier_of(file_json);

    EXPECT_EQ(missing_from(reader, identifier), std::vector<std::string>{identifier.to_string()});

    put(*store, file_json);

    EXPECT_TRUE(missing_from(reader, identifier).empty());
}

TEST(ReaderTest, EveryMissingExtensionIsNamedAtOnce) {
    const auto store = std::make_shared<MemorySource>();
    Reader reader(store, {});
    const auto first_json = directory_json("first", {});
    const auto second_json = directory_json("second", {});
    const auto first = identifier_of(first_json).to_string();
    const auto second = identifier_of(second_json).to_string();
    const auto held = put(*store, directory_json("held", {second})).to_string();
    const auto top = put(*store, directory_json("top", {first, held}));

    EXPECT_EQ(missing_from(reader, top), (std::vector<std::string>{first, second}));

    put(*store, first_json);

    EXPECT_EQ(missing_from(reader, top), std::vector<std::string>{second});

    put(*store, second_json);

    EXPECT_EQ(paths_in(reader, top),
              (std::vector<std::string>{"first", "held", "second", "top"}));
}

TEST(ReaderTest, WhatIsNoFileOrDirectoryIsRefused) {
    const std::string reason = "Neither a file nor a directory bundle: sha256/";

    EXPECT_TRUE(contains(refusal_of(R"({"contents": "elsewhere"})"), reason));
    EXPECT_TRUE(contains(refusal_of("{}"), reason));
    EXPECT_TRUE(contains(refusal_of(R"({"contents": "{}", "signature": ""})"), reason));
}

TEST(ReaderTest, WhatIsNotABundleIsRefused) {
    const std::string text = "not a bundle";
    const auto reason = refusal_of(text);

    EXPECT_TRUE(contains(reason, "must be JSON"));
    EXPECT_TRUE(contains(reason, identifier_of(text).to_string()));
}

TEST(ReaderTest, ExtensionThatIsNotABundleIsNamed) {
    const auto store = std::make_shared<MemorySource>();
    Reader reader(store, {});
    const auto extension = put(*store, "not a bundle").to_string();
    const auto top = put(*store, directory_json("top", {extension}));

    EXPECT_TRUE(contains(refusal(reader, top), extension));
}

TEST(ReaderTest, ExtensionThatCannotBeFollowedIsRefused) {
    EXPECT_TRUE(contains(refusal_of(directory_json("top", {"sha256/aa"})), "not hex digits"));
    EXPECT_TRUE(contains(refusal_of(directory_json("top", {"sha256"})), "missing hash"));
}

TEST(ReaderTest, EncryptedExtensionIsRefusedWithoutItsKey) {
    const std::string key(64, 'b');
    const auto path = identifier_of("ciphertext").to_string() + "/AES256-CBC/" + key;

    const auto reason = refusal_of(directory_json("top", {path}));

    EXPECT_TRUE(contains(reason, "encrypted"));
    EXPECT_FALSE(contains(reason, key));
}

TEST(ReaderTest, WhatDoesNotMatchItsAddressIsRefused) {
    const auto store = std::make_shared<MemorySource>();
    Reader reader(store, {});
    const auto identifier = identifier_of(file_json);

    store->put(identifier, Converter::bytes_of("{\"contents\": []}"));

    EXPECT_TRUE(contains(refusal(reader, identifier), "does not match its address"));
}

TEST(ReaderTest, BundleOverTheLimitIsRefused) {
    const auto store = std::make_shared<MemorySource>();
    const auto text = std::string(file_json);
    Reader::Limits exact;
    Reader::Limits short_by_one;

    exact.bundle_bytes = text.size();
    short_by_one.bundle_bytes = text.size() - 1;

    Reader roomy(store, exact);
    Reader cramped(store, short_by_one);

    const auto identifier = put(*store, text);

    EXPECT_EQ(refusal(roomy, identifier), "");
    EXPECT_TRUE(contains(refusal(cramped, identifier), "holds over 39 bytes"));

    put_compressed(*store, text);

    // Another reader, as the first has it cached.
    Reader roomy_again(store, exact);

    EXPECT_EQ(refusal(roomy_again, identifier), "");
    EXPECT_TRUE(contains(refusal(cramped, identifier), "holds over 39 bytes"));
}

TEST(ReaderTest, BundleReadIsKept) {
    const auto store = std::make_shared<MemorySource>();
    Reader reader(store, {});
    const auto extension = put(*store, directory_json("extension", {}));
    const auto top = put(*store, directory_json("top", {extension.to_string()}));
    const auto contents = contents_of(reader, top);

    ASSERT_TRUE(store->remove(top));
    ASSERT_TRUE(store->remove(extension));

    EXPECT_EQ(contents_of(reader, top), contents);
    // Read only as part of another.
    EXPECT_FALSE(missing_from(reader, extension).empty());
}

TEST(ReaderTest, BundleReadLongestAgoIsLetGo) {
    const auto store = std::make_shared<MemorySource>();
    Reader::Limits limits;
    limits.cached_bundles = 2;
    Reader reader(store, limits);
    const auto first = put(*store, directory_json("first", {}));
    const auto second = put(*store, directory_json("second", {}));
    const auto third = put(*store, directory_json("third", {}));

    (void)contents_of(reader, first);
    (void)contents_of(reader, second);
    (void)contents_of(reader, first);
    (void)contents_of(reader, third);

    ASSERT_TRUE(store->remove(first));
    ASSERT_TRUE(store->remove(second));
    ASSERT_TRUE(store->remove(third));

    EXPECT_TRUE(missing_from(reader, first).empty());
    EXPECT_FALSE(missing_from(reader, second).empty());
    EXPECT_TRUE(missing_from(reader, third).empty());
}

TEST(ReaderTest, NeedsAStoreAndRoom) {
    const auto store = std::make_shared<MemorySource>();
    Reader::Limits no_bytes;
    Reader::Limits no_bundles;

    no_bytes.bundle_bytes = 0;
    no_bundles.cached_bundles = 0;

    EXPECT_THROW(Reader(nullptr, {}), std::invalid_argument);
    EXPECT_THROW(Reader(store, no_bytes), std::invalid_argument);
    EXPECT_THROW(Reader(store, no_bundles), std::invalid_argument);
}

// Each thread reads two bundles by turns where only one is cached, so that
// they are cached, found, and let go of at once, which ThreadSanitizer checks.
TEST(ReaderTest, ThreadsReadAtOnce) {
    constexpr std::size_t thread_count = 8;
    constexpr std::size_t read_count = 100;
    const auto store = std::make_shared<MemorySource>();
    Reader::Limits limits;
    limits.cached_bundles = 1;
    Reader reader(store, limits);
    const auto first = put(*store, directory_json("first", {}));
    const auto second = put(*store, directory_json("second", {}));
    std::vector<std::size_t> right(thread_count);
    std::vector<std::thread> threads;

    threads.reserve(thread_count);

    for (std::size_t index = 0; index < thread_count; ++index) {
        threads.emplace_back([&, index] {
            for (std::size_t round = 0; round < read_count; ++round) {
                if (holds_only(reader, first, "first") && holds_only(reader, second, "second")) {
                    ++right.at(index);
                }
            }
        });
    }

    for (auto& thread : threads) {
        thread.join();
    }

    EXPECT_EQ(right, std::vector<std::size_t>(thread_count, read_count));
}
