#include <gtest/gtest.h>
#include <cstddef>
#include <optional>
#include <string>
#include <vector>

#include "msg/Channel.hpp"
#include "msg/Message.hpp"
#include "storage/DataAlreadyHeld.hpp"
#include "storage/DataStored.hpp"
#include "storage/Identifier.hpp"
#include "storage/Received.hpp"
#include "storage/Zlib.hpp"
#include "storage/tests/Fixtures.hpp"
#include "types/Converter.hpp"

using fixtures::hello_hash;
using fixtures::MemorySource;
using msg::Channel;
using std::nullopt;
using std::size_t;
using std::string;
using std::vector;
using storage::DataAlreadyHeld;
using storage::DataStored;
using storage::Identifier;
using storage::Received;
using storage::store_received;
using storage::Zlib;
using types::Converter;
using namespace std::chrono_literals;

// The tests only look for these, which are posted from another file, so
// nothing here would make their messages' virtual to_string().
template class msg::Message<DataAlreadyHeld>;
template class msg::Message<DataStored>;

namespace {

// Enough for a test's content to decompress to.
constexpr size_t enough = 1024;

// The SHA-256 of "abc" (FIPS 180-2 B.1).
constexpr auto abc_hash = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";

Identifier hello() {
    return {"sha256", hello_hash};
}

Identifier node() {
    return {"sha256", abc_hash};
}

// Each data.stored posted to channel so far, as text.
vector<string> posted_to(Channel& channel) {
    vector<string> posted;

    while (const auto stored = channel.next<DataStored>(0ms)) {
        posted.emplace_back(*stored);
    }

    return posted;
}

} // namespace

TEST(ReceivedTest, ContentIsStoredAndPostedAsFromItsNode) {
    const MemorySource store;
    const auto body = Converter::bytes_of("hello");
    Channel stored(DataStored::name);

    EXPECT_EQ(store_received(store, hello(), body, enough, node()), Received::Stored);
    EXPECT_EQ(store.get(hello()), body);
    EXPECT_EQ(posted_to(stored), vector<string>{string(DataStored{hello(), node(), body.size()})});
}

// As from a client whose connection carries no verified signature.
TEST(ReceivedTest, ContentFromNoNodeIsPostedAsFromNone) {
    const MemorySource store;
    const auto body = Converter::bytes_of("hello");
    Channel stored(DataStored::name);

    EXPECT_EQ(store_received(store, hello(), body, enough, nullopt), Received::Stored);
    EXPECT_EQ(posted_to(stored), vector<string>{string(DataStored{hello(), nullopt, body.size()})});
}

TEST(ReceivedTest, CompressedContentIsStoredAsItCame) {
    const MemorySource store;
    const auto body = Zlib::compress(Converter::bytes_of("hello"), Zlib::max_level);
    Channel stored(DataStored::name);

    EXPECT_EQ(store_received(store, hello(), body, enough, node()), Received::Stored);
    EXPECT_EQ(store.get(hello()), body);
    EXPECT_EQ(posted_to(stored), vector<string>{string(DataStored{hello(), node(), body.size()})});
}

// The body held may be compressed otherwise, and is left as it is.
TEST(ReceivedTest, ContentAlreadyHeldIsLeftAndPostedAsSuch) {
    const MemorySource store;
    const auto held = Zlib::compress(Converter::bytes_of("hello"), Zlib::max_level);

    store.put(hello(), held);
    Channel stored(DataStored::name);
    Channel already_held(DataAlreadyHeld::name);

    EXPECT_EQ(store_received(store, hello(), Converter::bytes_of("hello"), enough, node()),
              Received::AlreadyHeld);
    EXPECT_EQ(store.get(hello()), held);
    EXPECT_TRUE(posted_to(stored).empty());
    EXPECT_EQ(string(already_held.next<DataAlreadyHeld>(0ms).value_or(DataAlreadyHeld{node()})),
              hello().to_string());
}

TEST(ReceivedTest, WhatIsNotTheContentIsNeitherStoredNorPosted) {
    const MemorySource store;
    Channel stored(DataStored::name);

    EXPECT_EQ(store_received(store, hello(), Converter::bytes_of("world"), enough, node()),
              Received::WrongContent);
    EXPECT_FALSE(store.has(hello()));
    EXPECT_TRUE(posted_to(stored).empty());
}

// Whoever sent it is told so, whatever is held.
TEST(ReceivedTest, WhatIsNotTheContentIsSaidToBeSoThoughTheContentIsHeld) {
    const MemorySource store;

    store.put(hello(), Converter::bytes_of("hello"));

    EXPECT_EQ(store_received(store, hello(), Converter::bytes_of("world"), enough, node()),
              Received::WrongContent);
}

TEST(ReceivedTest, ContentDecompressingPastTheLimitIsNotStored) {
    const MemorySource store;
    const auto content = Converter::bytes_of("hello");
    const auto body = Zlib::compress(content, Zlib::max_level);

    EXPECT_EQ(store_received(store, hello(), body, content.size() - 1, node()),
              Received::WrongContent);
    EXPECT_FALSE(store.has(hello()));
}
