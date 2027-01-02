#include <gtest/gtest.h>
#include <cstddef>
#include <string>
#include <thread>
#include <vector>

#include "msg/Channel.hpp"
#include "msg/Message.hpp"
#include "storage/DataShunned.hpp"
#include "storage/Identifier.hpp"
#include "storage/ShunnedContent.hpp"
#include "storage/tests/Fixtures.hpp"
#include "types/Converter.hpp"

using fixtures::hello_hash;
using msg::Channel;
using std::size_t;
using std::string;
using std::thread;
using std::to_string;
using std::vector;
using storage::DataShunned;
using storage::Identifier;
using storage::ShunnedContent;
using types::Converter;
using namespace std::chrono_literals;

// The tests only look for this, which is posted from another file, so nothing
// here would make its message's virtual to_string().
template class msg::Message<DataShunned>;

namespace {

Identifier hello() {
    return {"sha256", hello_hash};
}

Identifier world() {
    return Identifier::of(Converter::bytes_of("world"));
}

// Each data.shunned posted to channel so far, as text.
vector<string> posted_to(Channel& channel) {
    vector<string> posted;

    while (const auto shunned = channel.next<DataShunned>(0ms)) {
        posted.emplace_back(*shunned);
    }

    return posted;
}

} // namespace

TEST(ShunnedContentTest, StartsEmptyWhenGivenNothing) {
    const ShunnedContent shunned;

    EXPECT_FALSE(shunned.includes(hello()));
}

TEST(ShunnedContentTest, IncludesWhatItStartsWithAndPostsNothingOfIt) {
    Channel channel(DataShunned::name);
    ShunnedContent shunned({hello()});

    EXPECT_TRUE(shunned.includes(hello()));
    EXPECT_FALSE(shunned.includes(world()));

    shunned.shun(hello());

    EXPECT_EQ(posted_to(channel), vector<string>{});
}

TEST(ShunnedContentTest, IncludesWhatIsShunnedAndPostsItOnce) {
    Channel channel(DataShunned::name);
    ShunnedContent shunned;

    shunned.shun(hello());

    EXPECT_TRUE(shunned.includes(hello()));
    EXPECT_FALSE(shunned.includes(world()));
    EXPECT_EQ(posted_to(channel), vector<string>{hello().to_string()});

    shunned.shun(hello());

    EXPECT_TRUE(shunned.includes(hello()));
    EXPECT_EQ(posted_to(channel), vector<string>{});
}

TEST(ShunnedContentTest, PostsWhatSeveralThreadsShunOnce) {
    constexpr size_t thread_count = 4;
    constexpr size_t content_count = 100;
    Channel channel(DataShunned::name);
    ShunnedContent shunned;
    vector<Identifier> contents;
    vector<thread> threads;

    contents.reserve(content_count);
    threads.reserve(thread_count);

    for (size_t index = 0; index < content_count; ++index) {
        contents.push_back(Identifier::of(Converter::bytes_of(to_string(index))));
    }

    for (size_t index = 0; index < thread_count; ++index) {
        threads.emplace_back([&shunned, &contents] {
            for (const auto& content : contents) {
                shunned.shun(content);
                EXPECT_TRUE(shunned.includes(content));
            }
        });
    }

    for (auto& running : threads) {
        running.join();
    }

    EXPECT_EQ(posted_to(channel).size(), content_count);
}
