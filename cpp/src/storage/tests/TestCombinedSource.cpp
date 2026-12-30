#include <gtest/gtest.h>
#include <filesystem>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>

#include "io/tests/Fixtures.hpp"
#include "storage/CombinedSource.hpp"
#include "storage/HashPrefix.hpp"
#include "storage/Identifier.hpp"
#include "storage/tests/Fixtures.hpp"
#include "types/Converter.hpp"

using fixtures::hello;
using fixtures::hello_hash;
using fixtures::MemorySource;
using fixtures::ScratchDirectory;
using fixtures::write_file;
using std::invalid_argument;
using std::make_shared;
using std::nullopt;
using std::filesystem::create_directories;
using storage::CombinedSource;
using storage::HashPrefix;
using storage::Identifier;
using types::Converter;

namespace {

// The SHA-256 digest of nothing, as `shasum -a 256` gives it.
constexpr auto empty_hash = "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855";

} // namespace

TEST(CombinedSourceTest, PutWithNoSourceIsRefused) {
    const auto combined = CombinedSource::create();
    const Identifier identifier("sha256", hello_hash);

    EXPECT_THROW(combined->put(identifier, Converter::bytes_of(hello)), invalid_argument);
}

TEST(CombinedSourceTest, PutGoesToTheFirstSourceAdded) {
    const auto combined = CombinedSource::create();
    const auto first = make_shared<MemorySource>();
    const auto second = make_shared<MemorySource>();
    const Identifier identifier("sha256", hello_hash);

    combined->add(first);
    combined->add(second);
    combined->put(identifier, Converter::bytes_of(hello));

    EXPECT_EQ(first->get(identifier), Converter::bytes_of(hello));
    EXPECT_FALSE(second->has(identifier));
}

TEST(CombinedSourceTest, HasAndGetLookInEverySource) {
    const auto combined = CombinedSource::create();
    const auto first = make_shared<MemorySource>();
    const auto second = make_shared<MemorySource>();
    const Identifier identifier("sha256", hello_hash);

    combined->add(first);
    combined->add(second);
    second->put(identifier, Converter::bytes_of(hello));

    EXPECT_TRUE(combined->has(identifier));
    EXPECT_EQ(combined->get(identifier), Converter::bytes_of(hello));
}

TEST(CombinedSourceTest, DataInNoSourceIsNotThere) {
    const auto combined = CombinedSource::create();
    const Identifier identifier("sha256", hello_hash);

    combined->add(make_shared<MemorySource>());

    EXPECT_FALSE(combined->has(identifier));
    EXPECT_EQ(combined->get(identifier), nullopt);
}

TEST(CombinedSourceTest, AddDirectoryReadsFromIt) {
    const ScratchDirectory directory;
    const auto combined = CombinedSource::create();
    const Identifier identifier("sha256", hello_hash);

    write_file(directory.path() / "sha256" / "2cf" / hello_hash, hello);
    combined->add(directory.path());

    EXPECT_TRUE(combined->has(identifier));
    EXPECT_EQ(combined->get(identifier), Converter::bytes_of(hello));
}

TEST(CombinedSourceTest, AddSubdirectoriesAddsEachDirectoryInIt) {
    const ScratchDirectory directory;
    const auto combined = CombinedSource::create();
    const Identifier identifier("sha256", hello_hash);

    create_directories(directory.path() / "first");
    write_file(directory.path() / "second" / "sha256" / "2cf" / hello_hash, hello);
    write_file(directory.path() / "not-a-directory", hello);
    combined->add_subdirectories(directory.path());

    EXPECT_TRUE(combined->has(identifier));
    EXPECT_EQ(combined->get(identifier), Converter::bytes_of(hello));
}

TEST(CombinedSourceTest, AddSubdirectoriesOfAMissingDirectoryAddsNothing) {
    const ScratchDirectory directory;
    const auto combined = CombinedSource::create();

    combined->add_subdirectories(directory.path() / "missing");

    EXPECT_THROW(combined->put(Identifier("sha256", hello_hash), Converter::bytes_of(hello)),
                 invalid_argument);
}

// So that what is removed is not still found in another source.
TEST(CombinedSourceTest, RemoveTakesFromEverySource) {
    const auto combined = CombinedSource::create();
    const auto first = make_shared<MemorySource>();
    const auto second = make_shared<MemorySource>();
    const Identifier identifier("sha256", hello_hash);

    combined->add(first);
    combined->add(second);
    first->put(identifier, Converter::bytes_of(hello));
    second->put(identifier, Converter::bytes_of(hello));

    EXPECT_TRUE(combined->remove(identifier));
    EXPECT_FALSE(combined->has(identifier));
    EXPECT_FALSE(combined->remove(identifier));
}

// What one source removed is removed, though the sources after it hold none.
TEST(CombinedSourceTest, RemoveFromOneSourceOfTwo) {
    const auto combined = CombinedSource::create();
    const auto first = make_shared<MemorySource>();
    const auto second = make_shared<MemorySource>();
    const Identifier identifier("sha256", hello_hash);

    combined->add(first);
    combined->add(second);
    first->put(identifier, Converter::bytes_of(hello));

    EXPECT_TRUE(combined->remove(identifier));
    EXPECT_FALSE(combined->has(identifier));
}

TEST(CombinedSourceTest, RemoveFromNoSourceRemovesNothing) {
    const auto combined = CombinedSource::create();

    EXPECT_FALSE(combined->remove(Identifier("sha256", hello_hash)));
}

// Each source's bodies count, though two hold the same content.
TEST(CombinedSourceTest, SizeIsWhatEverySourceHolds) {
    const auto combined = CombinedSource::create();
    const auto first = make_shared<MemorySource>();
    const auto second = make_shared<MemorySource>();
    const Identifier identifier("sha256", hello_hash);

    combined->add(first);
    combined->add(second);
    first->put(identifier, Converter::bytes_of(hello));
    second->put(identifier, Converter::bytes_of("hello, compressed"));

    EXPECT_EQ(combined->size(), 22U);
}

TEST(CombinedSourceTest, SizeOfNoSourceIsNothing) {
    EXPECT_EQ(CombinedSource::create()->size(), 0U);
}

TEST(CombinedSourceTest, HeldNamesWhatEverySourceHoldsOnceWithAllItTakes) {
    const auto combined = CombinedSource::create();
    const auto first = make_shared<MemorySource>();
    const auto second = make_shared<MemorySource>();
    const Identifier hello_identifier("sha256", hello_hash);
    const Identifier empty_identifier("sha256", empty_hash);

    combined->add(first);
    combined->add(second);
    first->put(hello_identifier, Converter::bytes_of(hello));
    second->put(hello_identifier, Converter::bytes_of("hello, compressed"));
    second->put(empty_identifier, {});

    const auto held = combined->held();

    ASSERT_EQ(held.size(), 2U);
    EXPECT_EQ(held.front().identifier, hello_identifier);
    EXPECT_EQ(held.front().size, 22U);
    EXPECT_EQ(held.back().identifier, empty_identifier);
    EXPECT_EQ(held.back().size, 0U);
}

TEST(CombinedSourceTest, StartingWithNamesWhatEverySourceHoldsOnce) {
    const auto combined = CombinedSource::create();
    const auto first = make_shared<MemorySource>();
    const auto second = make_shared<MemorySource>();
    const Identifier hello_identifier("sha256", hello_hash);
    const Identifier empty_identifier("sha256", empty_hash);

    combined->add(first);
    combined->add(second);
    first->put(hello_identifier, Converter::bytes_of(hello));
    second->put(hello_identifier, Converter::bytes_of(hello));
    second->put(empty_identifier, {});

    const auto hello_found = combined->starting_with(HashPrefix::parse("2cf"));
    const auto empty_found = combined->starting_with(HashPrefix::parse("e3"));

    ASSERT_EQ(hello_found.size(), 1U);
    EXPECT_EQ(hello_found.front().hash(), hello_hash);
    ASSERT_EQ(empty_found.size(), 1U);
    EXPECT_EQ(empty_found.front().hash(), empty_hash);
    EXPECT_TRUE(combined->starting_with(HashPrefix::parse("0")).empty());
}
