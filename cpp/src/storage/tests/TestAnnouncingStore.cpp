#include <gtest/gtest.h>
#include <future>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include "msg/Channel.hpp"
#include "msg/Message.hpp"
#include "storage/AnnouncingStore.hpp"
#include "storage/CombinedSource.hpp"
#include "storage/DataStored.hpp"
#include "storage/HashPrefix.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"
#include "storage/StorageFull.hpp"
#include "storage/StorageGate.hpp"
#include "storage/tests/Fixtures.hpp"
#include "types/Converter.hpp"

using fixtures::MemorySource;
using msg::Channel;
using std::async;
using std::future_status;
using std::invalid_argument;
using std::launch;
using std::make_shared;
using std::make_unique;
using std::runtime_error;
using std::shared_ptr;
using std::string;
using std::vector;
using storage::AnnouncingStore;
using storage::CombinedSource;
using storage::DataStored;
using storage::HashPrefix;
using storage::IDataSource;
using storage::Identifier;
using storage::StorageFull;
using storage::StorageGate;
using types::Converter;
using namespace std::chrono_literals;

// The tests only look for this, which is posted from another file, so nothing
// here would make its message's virtual to_string().
template class msg::Message<DataStored>;

namespace {

// How long is waited for what never comes.
constexpr auto brief = 20ms;

void post_full(bool full) {
    Channel::post(StorageFull::name, StorageFull{full});
}

// Each data.stored posted to channel so far, as text.
vector<string> posted_to(Channel& channel) {
    vector<string> posted;

    while (const auto stored = channel.next<DataStored>(0ms)) {
        posted.emplace_back(*stored);
    }

    return posted;
}

class AnnouncingStoreTest : public testing::Test {
protected:
    [[nodiscard]] const IDataSource::Data& body() const { return m_body; }
    [[nodiscard]] const Identifier& identifier() const { return m_identifier; }
    [[nodiscard]] const Identifier& node() const { return m_node; }
    [[nodiscard]] const shared_ptr<MemorySource>& kept() const { return m_kept; }
    [[nodiscard]] StorageGate& storage_gate() { return m_storage_gate; }
    [[nodiscard]] Channel& stored() { return m_stored; }
    [[nodiscard]] AnnouncingStore& store() { return m_store; }

private:
    IDataSource::Data m_body = Converter::bytes_of("hello");
    Identifier m_identifier = Identifier::of(m_body);
    Identifier m_node = Identifier::of(Converter::bytes_of("node"));
    shared_ptr<MemorySource> m_kept = make_shared<MemorySource>();
    StorageGate m_storage_gate;
    Channel m_stored{DataStored::name};
    AnnouncingStore m_store{m_kept, m_node, m_storage_gate};
};

} // namespace

TEST_F(AnnouncingStoreTest, WhatIsPutIsStoredAndPostedAsFromThisNode) {
    post_full(false);
    store().put(identifier(), body());

    EXPECT_EQ(kept()->get(identifier()), body());
    EXPECT_EQ(posted_to(stored()),
              vector<string>{string(DataStored{identifier(), node(), body().size()})});
}

TEST_F(AnnouncingStoreTest, WhatIsPutWaitsForRoom) {
    post_full(true);

    auto done = async(launch::async, [this] { store().put(identifier(), body()); });

    EXPECT_EQ(done.wait_for(brief), future_status::timeout);
    EXPECT_TRUE(posted_to(stored()).empty());

    post_full(false);
    done.get();
    EXPECT_TRUE(kept()->has(identifier()));
    EXPECT_EQ(posted_to(stored()).size(), 1U);
}

TEST_F(AnnouncingStoreTest, WhatIsPutWithNoStorageGateIsStoredAndPostedAtOnce) {
    const AnnouncingStore store(kept(), node());

    post_full(true);
    store.put(identifier(), body());

    EXPECT_EQ(kept()->get(identifier()), body());
    EXPECT_EQ(posted_to(stored()),
              vector<string>{string(DataStored{identifier(), node(), body().size()})});
}

TEST_F(AnnouncingStoreTest, WhatThereIsNoRoomForIsNeitherStoredNorPosted) {
    StorageGate full(brief);
    const AnnouncingStore store(kept(), node(), full);

    EXPECT_THROW(store.put(identifier(), body()), runtime_error);
    EXPECT_FALSE(kept()->has(identifier()));
    EXPECT_TRUE(posted_to(stored()).empty());
}

TEST_F(AnnouncingStoreTest, WhatCannotBeStoredIsNotPosted) {
    // It has nowhere to put anything, and says so.
    const AnnouncingStore store(CombinedSource::create(), node(), storage_gate());

    post_full(false);

    EXPECT_THROW(store.put(identifier(), body()), invalid_argument);
    EXPECT_TRUE(posted_to(stored()).empty());
}

TEST_F(AnnouncingStoreTest, WhatTheStoreHoldsIsHeld) {
    const auto prefix = HashPrefix::parse(identifier().hash().substr(0, 4));

    EXPECT_FALSE(store().has(identifier()));

    kept()->put(identifier(), body());

    EXPECT_TRUE(store().has(identifier()));
    EXPECT_EQ(store().get(identifier()), body());
    EXPECT_EQ(store().size(), body().size());
    ASSERT_EQ(store().held().size(), 1U);
    EXPECT_EQ(store().held().front().identifier, identifier());
    EXPECT_EQ(store().starting_with(prefix), IDataSource::Identifiers{identifier()});
}

TEST_F(AnnouncingStoreTest, WhatIsRemovedIsRemovedFromTheStore) {
    kept()->put(identifier(), body());

    EXPECT_TRUE(store().remove(identifier()));
    EXPECT_FALSE(kept()->has(identifier()));
    EXPECT_FALSE(store().remove(identifier()));
}

TEST_F(AnnouncingStoreTest, OnceStoppedNothingIsPut) {
    post_full(false);
    store().stop();

    EXPECT_THROW(store().put(identifier(), body()), runtime_error);
    EXPECT_FALSE(kept()->has(identifier()));
    EXPECT_TRUE(posted_to(stored()).empty());
}

// Whether it is held or not: a build of what is all held ends too.
TEST_F(AnnouncingStoreTest, OnceStoppedNothingIsAskedAbout) {
    kept()->put(identifier(), body());
    store().stop();

    EXPECT_THROW((void)store().has(identifier()), runtime_error);
    EXPECT_THROW((void)store().has(node()), runtime_error);
}

// An export only reads, and ends too.
TEST_F(AnnouncingStoreTest, OnceStoppedNothingIsRead) {
    kept()->put(identifier(), body());
    store().stop();

    EXPECT_THROW((void)store().get(identifier()), runtime_error);
}

TEST_F(AnnouncingStoreTest, NoStoreIsRefused) {
    EXPECT_THROW((void)make_unique<AnnouncingStore>(nullptr, node(), storage_gate()),
                 invalid_argument);
}
