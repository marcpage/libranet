#include <gtest/gtest.h>
#include <memory>
#include <optional>

#include "storage/CombinedSource.hpp"
#include "storage/HashPrefix.hpp"
#include "storage/Identifier.hpp"
#include "storage/MemorySource.hpp"
#include "storage/tests/Fixtures.hpp"
#include "types/Converter.hpp"

using fixtures::hello;
using fixtures::hello_hash;
using fixtures::ScratchDirectory;
using std::make_shared;
using std::nullopt;
using storage::CombinedSource;
using storage::HashPrefix;
using storage::Identifier;
using storage::MemorySource;
using types::Converter;

namespace {

// The SHA-256 digest of nothing, as `shasum -a 256` gives it.
constexpr auto empty_hash = "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855";

} // namespace

TEST(MemorySourceTest, GivesBackWhatWasPut) {
    const MemorySource source;
    const Identifier identifier("sha256", hello_hash);

    source.put(identifier, Converter::bytes_of(hello));

    EXPECT_TRUE(source.has(identifier));
    EXPECT_EQ(source.get(identifier), Converter::bytes_of(hello));
}

TEST(MemorySourceTest, WhatWasNotPutIsNotThere) {
    const MemorySource source;
    const Identifier identifier("sha256", hello_hash);

    source.put(Identifier("sha256", empty_hash), {});

    EXPECT_FALSE(source.has(identifier));
    EXPECT_EQ(source.get(identifier), nullopt);
}

TEST(MemorySourceTest, PutAgainReplacesTheBody) {
    const MemorySource source;
    const Identifier identifier("sha256", hello_hash);

    source.put(identifier, Converter::bytes_of(hello));
    source.put(identifier, Converter::bytes_of("hello, compressed"));

    EXPECT_EQ(source.get(identifier), Converter::bytes_of("hello, compressed"));
}

TEST(MemorySourceTest, RemoveSaysWhetherThereWasABody) {
    const MemorySource source;
    const Identifier identifier("sha256", hello_hash);

    source.put(identifier, Converter::bytes_of(hello));

    EXPECT_TRUE(source.remove(identifier));
    EXPECT_FALSE(source.has(identifier));
    EXPECT_FALSE(source.remove(identifier));
}

TEST(MemorySourceTest, SizeIsOfTheBodiesAsPut) {
    const MemorySource source;

    EXPECT_EQ(source.size(), 0U);

    source.put(Identifier("sha256", hello_hash), Converter::bytes_of(hello));
    source.put(Identifier("sha256", empty_hash), Converter::bytes_of("abc"));

    EXPECT_EQ(source.size(), 8U);
}

TEST(MemorySourceTest, HeldIsEveryBodyAndTheBytesItTakes) {
    const MemorySource source;

    source.put(Identifier("sha256", hello_hash), Converter::bytes_of(hello));

    const auto held = source.held();

    ASSERT_EQ(held.size(), 1U);
    EXPECT_EQ(held.front().identifier, Identifier("sha256", hello_hash));
    EXPECT_EQ(held.front().size, 5U);
}

TEST(MemorySourceTest, StartingWithMatchesTheWholePrefix) {
    const MemorySource source;

    source.put(Identifier("sha256", hello_hash), Converter::bytes_of(hello));
    source.put(Identifier("sha256", empty_hash), {});

    const auto found = source.starting_with(HashPrefix::parse("2CF2"));

    ASSERT_EQ(found.size(), 1U);
    EXPECT_EQ(found.front().hash(), hello_hash);
    EXPECT_TRUE(source.starting_with(HashPrefix::parse("2cf3")).empty());
}

// As the node reads it: after the directory content is stored in, which alone
// is put to.
TEST(MemorySourceTest, ManagerReadsItAfterItsDirectory) {
    const ScratchDirectory directory;
    const auto combined = CombinedSource::create();
    const auto source = make_shared<MemorySource>();
    const Identifier shipped("sha256", hello_hash);
    const Identifier stored("sha256", empty_hash);

    source->put(shipped, Converter::bytes_of(hello));
    combined->add(directory.path());
    combined->add(source);
    combined->put(stored, Converter::bytes_of("abc"));

    EXPECT_FALSE(source->has(stored));
    EXPECT_EQ(combined->get(shipped), Converter::bytes_of(hello));
    EXPECT_EQ(combined->starting_with(HashPrefix::parse("2cf")).size(), 1U);
}
