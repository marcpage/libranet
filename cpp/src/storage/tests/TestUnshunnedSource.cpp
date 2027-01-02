#include <gtest/gtest.h>
#include <memory>
#include <optional>
#include <stdexcept>

#include "storage/HashPrefix.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"
#include "storage/ShunnedContent.hpp"
#include "storage/UnshunnedSource.hpp"
#include "storage/tests/Fixtures.hpp"
#include "types/Converter.hpp"

using fixtures::MemorySource;
using std::invalid_argument;
using std::make_shared;
using std::nullopt;
using std::shared_ptr;
using storage::HashPrefix;
using storage::IDataSource;
using storage::Identifier;
using storage::ShunnedContent;
using storage::UnshunnedSource;
using testing::Test;
using types::Converter;

namespace {

// Each test has a source over a store that holds two objects, one of them
// shunned.
class UnshunnedSourceTest : public Test {
protected:
    void SetUp() override {
        m_store->put(kept(), kept_body());
        m_store->put(shunned(), shunned_body());
        m_shunned->shun(shunned());
    }

    [[nodiscard]] static IDataSource::Data kept_body() {
        return Converter::bytes_of("kept");
    }

    [[nodiscard]] static IDataSource::Data shunned_body() {
        return Converter::bytes_of("shunned");
    }

    [[nodiscard]] static Identifier kept() {
        return Identifier::of(kept_body());
    }

    [[nodiscard]] static Identifier shunned() {
        return Identifier::of(shunned_body());
    }

    [[nodiscard]] const MemorySource& store() const {
        return *m_store;
    }

    void shun(const Identifier& identifier) const {
        m_shunned->shun(identifier);
    }

    [[nodiscard]] const UnshunnedSource& source() const {
        return m_source;
    }

private:
    shared_ptr<MemorySource> m_store = make_shared<MemorySource>();
    ShunnedContent::Ptr m_shunned = make_shared<ShunnedContent>();
    UnshunnedSource m_source{m_store, m_shunned};
};

} // namespace

TEST_F(UnshunnedSourceTest, HasAndGetFindOnlyWhatIsNotShunned) {
    EXPECT_TRUE(source().has(kept()));
    EXPECT_EQ(source().get(kept()), kept_body());
    EXPECT_FALSE(source().has(shunned()));
    EXPECT_EQ(source().get(shunned()), nullopt);
}

TEST_F(UnshunnedSourceTest, WhatIsShunnedLaterIsNoLongerFound) {
    shun(kept());

    EXPECT_FALSE(source().has(kept()));
    EXPECT_EQ(source().get(kept()), nullopt);
}

TEST_F(UnshunnedSourceTest, WhatIsHeldIsListedWithoutWhatIsShunned) {
    const auto held = source().held();

    ASSERT_EQ(held.size(), 1U);
    EXPECT_EQ(held.front().identifier, kept());
    EXPECT_EQ(held.front().size, kept_body().size());
    EXPECT_EQ(source().size(), kept_body().size());
}

TEST_F(UnshunnedSourceTest, StartingWithLeavesOutWhatIsShunned) {
    const auto found = source().starting_with(HashPrefix::parse(kept().hash()));

    ASSERT_EQ(found.size(), 1U);
    EXPECT_EQ(found.front(), kept());
    EXPECT_TRUE(source().starting_with(HashPrefix::parse(shunned().hash())).empty());
}

TEST_F(UnshunnedSourceTest, PutStoresOnlyWhatIsNotShunned) {
    const auto body = Converter::bytes_of("new");
    const auto refused_body = Converter::bytes_of("refused");

    shun(Identifier::of(refused_body));
    source().put(Identifier::of(body), body);
    source().put(Identifier::of(refused_body), refused_body);

    EXPECT_EQ(store().get(Identifier::of(body)), body);
    EXPECT_FALSE(store().has(Identifier::of(refused_body)));
}

// What is shunned is the store beneath's to remove.
TEST_F(UnshunnedSourceTest, RemoveTakesOnlyWhatIsNotShunned) {
    EXPECT_TRUE(source().remove(kept()));
    EXPECT_FALSE(store().has(kept()));
    EXPECT_FALSE(source().remove(shunned()));
    EXPECT_TRUE(store().has(shunned()));
}

TEST(UnshunnedSourceMadeTest, NoStoreOrListIsRefused) {
    EXPECT_THROW(const UnshunnedSource refused(nullptr, make_shared<ShunnedContent>()),
                 invalid_argument);
    EXPECT_THROW(const UnshunnedSource refused(make_shared<MemorySource>(), nullptr),
                 invalid_argument);
}
