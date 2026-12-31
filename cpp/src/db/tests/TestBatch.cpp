#include <gtest/gtest.h>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>

#include "db/Batch.hpp"
#include "db/Database.hpp"
#include "db/Statement.hpp"
#include "db/tests/Fixtures.hpp"

using db::Batch;
using db::Database;
using db::SqliteError;
using db::Statement;
using fixtures::ScratchDirectory;
using std::int64_t;
using std::runtime_error;
using std::string;
using std::string_view;
using testing::Test;

namespace {

constexpr string_view names_schema =
    "CREATE TABLE IF NOT EXISTS names (name TEXT PRIMARY KEY)";

void add(Database& database, string_view name) {
    database.execute("INSERT INTO names (name) VALUES ('" + string(name) + "')");
}

// Whether batch throws what change does, a runtime_error.
bool throws(Batch& batch, const Batch::Record& change) {
    try {
        batch.record(change);
    } catch (const runtime_error&) {
        return true;
    }

    return false;
}

class BatchTest : public Test {
protected:
    [[nodiscard]] Database& database() noexcept;
    // How many names a connection of its own reads, and so are committed.
    [[nodiscard]] int64_t committed() const;

private:
    ScratchDirectory m_directory;
    Database m_database{m_directory.database(), names_schema};
};

Database& BatchTest::database() noexcept {
    return m_database;
}

int64_t BatchTest::committed() const {
    Database reader(m_directory.database(), names_schema);
    Statement statement(reader, "SELECT COUNT(*) FROM names");

    (void)statement.step();
    return statement.integer(0);
}

} // namespace

TEST_F(BatchTest, RecordsAreCommittedTogether) {
    Batch batch(database());

    batch.record([this] { add(database(), "alice"); });
    batch.record([this] { add(database(), "bob"); });

    EXPECT_EQ(committed(), 0);

    batch.commit();

    EXPECT_EQ(committed(), 2);
    EXPECT_EQ(batch.losses(), 0U);
}

TEST_F(BatchTest, RecordsAfterACommitWaitForTheNext) {
    Batch batch(database());

    batch.record([this] { add(database(), "alice"); });
    batch.commit();
    batch.record([this] { add(database(), "bob"); });

    EXPECT_EQ(committed(), 1);

    batch.commit();

    EXPECT_EQ(committed(), 2);
}

TEST_F(BatchTest, WhatIsLeftIsCommittedAtTheEnd) {
    {
        Batch batch(database());

        batch.record([this] { add(database(), "alice"); });
    }

    EXPECT_EQ(committed(), 1);
}

TEST_F(BatchTest, CommittingNoRecordsDoesNothing) {
    Batch batch(database());

    batch.commit();

    EXPECT_EQ(committed(), 0);
}

TEST_F(BatchTest, ARecordThatThrowsIsUndoneAlone) {
    Batch batch(database());

    batch.record([this] { add(database(), "alice"); });
    EXPECT_TRUE(throws(batch, [this] {
        add(database(), "bob");
        throw runtime_error("Not recorded");
    }));
    batch.record([this] { add(database(), "carol"); });
    batch.commit();

    EXPECT_EQ(committed(), 2);
    EXPECT_EQ(batch.losses(), 0U);
}

// As SQLite does itself on some errors, such as a full disk.
TEST_F(BatchTest, StartsAgainAfterARecordThatEndsItsTransaction) {
    Batch batch(database());

    EXPECT_TRUE(throws(batch, [this] {
        database().execute("ROLLBACK");
        throw runtime_error("Disk full");
    }));
    batch.record([this] { add(database(), "alice"); });

    EXPECT_EQ(committed(), 0);

    batch.commit();

    EXPECT_EQ(committed(), 1);
    EXPECT_EQ(batch.losses(), 1U);
}

TEST_F(BatchTest, StartsAgainAfterACommitThatFails) {
    Batch batch(database());

    batch.record([this] { add(database(), "alice"); });
    // Ended behind its back, which leaves SQLite no transaction to commit.
    database().execute("ROLLBACK");
    batch.commit();
    batch.record([this] { add(database(), "bob"); });
    batch.commit();

    EXPECT_EQ(committed(), 1);
    EXPECT_EQ(batch.losses(), 1U);
}

TEST_F(BatchTest, RecordsNothingWhileAnotherTransactionIsOpen) {
    const Database::Transaction transaction(database());
    Batch batch(database());

    EXPECT_THROW(batch.record([this] { add(database(), "alice"); }), SqliteError);
}
