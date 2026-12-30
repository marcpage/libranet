#include <gtest/gtest.h>
#include <filesystem>
#include <fstream>
#include <ios>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>

#include "db/Database.hpp"
#include "db/Statement.hpp"
#include "db/tests/Fixtures.hpp"

using db::DamagedError;
using db::Database;
using db::SqliteError;
using db::Statement;
using fixtures::ScratchDirectory;
using std::ifstream;
using std::ios;
using std::logic_error;
using std::ofstream;
using std::ostringstream;
using std::string;
using std::string_view;
using std::filesystem::canonical;
using std::filesystem::exists;
using std::filesystem::path;

namespace {

// A table of names, each held once, made only if it is missing.
constexpr string_view names_schema =
    "CREATE TABLE IF NOT EXISTS names (name TEXT PRIMARY KEY)";

// What a damaged database's file holds: no SQLite header.
constexpr string_view damage = "This was a database once, before the disk failed.";

void write_file(const path& file, string_view text) {
    ofstream(file, ios::binary) << text;
}

string contents_of(const path& file) {
    ostringstream contents;

    contents << ifstream(file, ios::binary).rdbuf();
    return contents.str();
}

// file, with suffix added to its name.
path beside(path file, string_view suffix) {
    return file += suffix;
}

// Whether name could be added to the names table in database, as it can be
// only when the table is there and does not hold name already.
bool adds(Database& database, string_view name) {
    try {
        database.execute("INSERT INTO names (name) VALUES ('" + string(name) + "')");
    } catch (const SqliteError&) {
        return false;
    }

    return true;
}

// What Database::execute() says when it cannot run sql on database, or
// nothing if it can.
string execute_error(Database& database, string_view sql) {
    try {
        database.execute(sql);
    } catch (const SqliteError& error) {
        return error.what();
    }

    return "";
}

// What Database's constructor says when it cannot open the database at
// path, or nothing if it can.
string open_error(const std::filesystem::path& path) {
    try {
        (void)Database(path, names_schema);
    } catch (const SqliteError& error) {
        return error.what();
    }

    return "";
}

} // namespace

TEST(DatabaseTest, MakesTheFile) {
    const ScratchDirectory directory;

    (void)Database(directory.database(), names_schema);

    EXPECT_TRUE(exists(directory.database()));
}

TEST(DatabaseTest, MakesTheTablesOfItsSchema) {
    const ScratchDirectory directory;

    Database database(directory.database(), names_schema);

    EXPECT_TRUE(adds(database, "alice"));
}

TEST(DatabaseTest, KeepsWhatItHoldsWhenOpenedAgain) {
    const ScratchDirectory directory;

    {
        Database database(directory.database(), names_schema);

        ASSERT_TRUE(adds(database, "alice"));
    }

    Database database(directory.database(), names_schema);

    EXPECT_FALSE(adds(database, "alice"));
    EXPECT_TRUE(adds(database, "bob"));
}

// As the Python node's database does, changes go to a log beside the
// database first.
TEST(DatabaseTest, WritesAheadToALog) {
    const ScratchDirectory directory;
    Database database(directory.database(), names_schema);

    ASSERT_TRUE(adds(database, "alice"));

    EXPECT_TRUE(exists(directory.database().string() + "-wal"));
}

TEST(DatabaseTest, DoesNotSyncEachCommit) {
    constexpr int normal = 1; // As SQLite numbers it; it syncs each commit at 2
    const ScratchDirectory directory;
    Database database(directory.database(), names_schema);
    Statement statement(database, "PRAGMA synchronous");

    ASSERT_TRUE(statement.step());

    EXPECT_EQ(statement.integer(0), normal);
}

TEST(DatabaseTest, FileThatCannotBeOpenedSaysWhy) {
    const ScratchDirectory directory;
    const auto path = directory.database().parent_path() / "missing" / "libranet.sqlite3";

    const auto error = open_error(path);

    EXPECT_EQ(error,
              "Cannot open the database " + path.string() + ": unable to open database file");
}

TEST(DatabaseTest, FileThatIsNotADatabaseSaysWhichItIs) {
    const ScratchDirectory directory;

    write_file(directory.database(), damage);

    EXPECT_EQ(open_error(directory.database()),
              "Cannot run SQL on " + canonical(directory.database()).string()
                  + ": file is not a database");
    EXPECT_THROW(const Database database(directory.database(), names_schema), DamagedError);
}

// Its header is whole, but the page that lists its tables is not.
TEST(DatabaseTest, DatabaseWhosePagesAreDamagedThrows) {
    constexpr auto header_size = 100;
    const ScratchDirectory directory;

    (void)Database(directory.database(), names_schema);
    write_file(directory.database(),
               contents_of(directory.database()).replace(header_size, damage.size(), damage));

    EXPECT_THROW(const Database database(directory.database(), names_schema), DamagedError);
}

TEST(DatabaseTest, OpenOrReplaceKeepsADatabaseThatIsWhole) {
    const ScratchDirectory directory;

    {
        Database database(directory.database(), names_schema);

        ASSERT_TRUE(adds(database, "alice"));
    }

    auto database = Database::open_or_replace(directory.database(), names_schema);

    EXPECT_FALSE(adds(database, "alice"));
    EXPECT_FALSE(exists(beside(directory.database(), ".damaged")));
}

TEST(DatabaseTest, OpenOrReplaceSetsADamagedFileAside) {
    const ScratchDirectory directory;

    write_file(directory.database(), damage);

    auto database = Database::open_or_replace(directory.database(), names_schema);

    EXPECT_TRUE(adds(database, "alice"));
    EXPECT_EQ(contents_of(beside(directory.database(), ".damaged")), damage);
}

TEST(DatabaseTest, OpenOrReplaceKeepsOnlyTheLastDamagedFile) {
    const ScratchDirectory directory;

    write_file(beside(directory.database(), ".damaged"), "older");
    write_file(beside(directory.database(), ".damaged-wal"), "older");
    write_file(directory.database(), damage);

    (void)Database::open_or_replace(directory.database(), names_schema);

    EXPECT_EQ(contents_of(beside(directory.database(), ".damaged")), damage);
    EXPECT_FALSE(exists(beside(directory.database(), ".damaged-wal")));
}

// Only damage is a reason to: another program may hold a database that is
// whole, or its schema be wrong.
TEST(DatabaseTest, OpenOrReplaceLeavesAFileThatIsNotDamaged) {
    const ScratchDirectory directory;
    Database holder(directory.database(), names_schema);

    holder.execute("BEGIN EXCLUSIVE");

    EXPECT_THROW((void)Database::open_or_replace(directory.database(), "CREATE TABLE others (id)"),
                 SqliteError);
    holder.execute("ROLLBACK");
    EXPECT_THROW((void)Database::open_or_replace(directory.database(), "CREATE TABLE names ("),
                 SqliteError);
    EXPECT_FALSE(exists(beside(directory.database(), ".damaged")));
}

// SQLite would take what a log left behind holds for the new database's.
TEST(DatabaseTest, OpenOrReplaceSetsTheLogAsideToo) {
    const ScratchDirectory directory;

    (void)Database(directory.database(), names_schema);

    // Still open, so SQLite does not remove the log. The log holds the name,
    // but not the first page, which would mend the damaged file.
    Database holder(directory.database(), names_schema);

    ASSERT_TRUE(adds(holder, "alice"));
    write_file(directory.database(), damage);

    auto database = Database::open_or_replace(directory.database(), names_schema);

    EXPECT_TRUE(adds(database, "alice"));
    EXPECT_TRUE(exists(beside(directory.database(), ".damaged-wal")));
}

TEST(DatabaseTest, SchemaThatCannotBeRunThrows) {
    const ScratchDirectory directory;

    EXPECT_THROW(const Database database(directory.database(), "CREATE TABLE names ("),
                 SqliteError);
}

TEST(DatabaseTest, SchemaIsMadeWholeOrNotAtAll) {
    const ScratchDirectory directory;
    constexpr string_view half_made =
        "CREATE TABLE names (name TEXT PRIMARY KEY); CREATE TABLE others (";

    EXPECT_THROW(const Database database(directory.database(), half_made), SqliteError);

    Database database(directory.database(), "");

    // The names table, made before the statement that failed, is not there.
    EXPECT_FALSE(adds(database, "alice"));
}

TEST(DatabaseTest, StatementThatCannotBeRunSaysWhy) {
    const ScratchDirectory directory;
    Database database(directory.database(), names_schema);

    const auto error = execute_error(database, "INSERT INTO missing (name) VALUES ('alice')");

    EXPECT_EQ(error, "Cannot run SQL on " + canonical(directory.database()).string()
                         + ": no such table: missing");
}

TEST(DatabaseTest, ChangesCommittedAreKept) {
    const ScratchDirectory directory;
    Database database(directory.database(), names_schema);

    {
        Database::Transaction transaction(database);

        ASSERT_TRUE(adds(database, "alice"));
        transaction.commit();
    }

    EXPECT_FALSE(adds(database, "alice"));
}

TEST(DatabaseTest, ChangesNotCommittedAreUndone) {
    const ScratchDirectory directory;
    Database database(directory.database(), names_schema);

    {
        const Database::Transaction transaction(database);

        ASSERT_TRUE(adds(database, "alice"));
    }

    EXPECT_TRUE(adds(database, "alice"));
}

TEST(DatabaseTest, OnlyOneTransactionIsOpenAtATime) {
    const ScratchDirectory directory;
    Database database(directory.database(), names_schema);
    const Database::Transaction transaction(database);

    EXPECT_THROW(const Database::Transaction inner(database), SqliteError);
}

TEST(DatabaseTest, TransactionIsCommittedOnce) {
    const ScratchDirectory directory;
    Database database(directory.database(), names_schema);
    Database::Transaction transaction(database);

    transaction.commit();

    EXPECT_THROW(transaction.commit(), logic_error);
}

TEST(DatabaseTest, CommitThatFailsThrows) {
    const ScratchDirectory directory;
    Database database(directory.database(), names_schema);
    Database::Transaction transaction(database);

    // Ended behind its back, which leaves SQLite no transaction to commit.
    database.execute("ROLLBACK");

    EXPECT_THROW(transaction.commit(), SqliteError);
}
