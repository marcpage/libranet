#include "Database.hpp"

#include <cstdint>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <string_view>

#include <sqlite3.h>

#include "logger/Logger.hpp"

using db::DamagedError;
using db::SqliteError;
using std::logic_error;
using std::string;
using std::string_view;
using std::uint8_t;
using std::filesystem::exists;
using std::filesystem::path;
using std::filesystem::remove;

namespace {

enum class Action : uint8_t {
    CloseDatabase,
    KeepDatabaseOpen,
};

// Throws what was being done when a call on connection failed, and what
// SQLite said of it.
void assert_sqlite3(bool condition, sqlite3* connection, string_view what,
                    Action action = Action::KeepDatabaseOpen) {
    if (!condition) {
        const auto error = string(what) + ": " + sqlite3_errmsg(connection);
        const auto code = sqlite3_errcode(connection);

        if (Action::CloseDatabase == action) {
            (void)sqlite3_close(connection);
        }

        if (SQLITE_CORRUPT == code || SQLITE_NOTADB == code) {
            throw DamagedError(error);
        }

        throw SqliteError(error);
    }
}

// A connection to the database in file, which makes the file if it is not
// there, for one thread to use. Throws SqliteError when it cannot be opened.
sqlite3* open_connection(const path& file) {
    constexpr int flags = SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_NOMUTEX;
    const auto name = file.string();
    sqlite3* connection = nullptr;
    // Opened before connection is passed on, as the order a call's
    // arguments are worked out in is not set.
    const auto result = sqlite3_open_v2(name.c_str(), &connection, flags, nullptr);

    // SQLite makes a connection that says what failed, unless it ran out
    // of memory making one, and it is closed once it has said it.
    assert_sqlite3(SQLITE_OK == result, connection, "Cannot open the database " + name,
                   Action::CloseDatabase);
    return connection;
}

// Undoes what the transaction open on connection changed. A destructor
// calls this, so a rollback that fails is not reported: one fails when no
// transaction is open, as when SQLite has rolled it back already on an
// error.
void roll_back(sqlite3* connection) noexcept {
    (void)sqlite3_exec(connection, "ROLLBACK", nullptr, nullptr, nullptr);
}

// Renames the database in file, and the log SQLite keeps beside it, which it
// would otherwise write to the next database there. Gives the new name.
path set_aside(const path& file) {
    const auto damaged = path(file) += ".damaged";

    // The database goes last, so that one cut short is done again.
    for (const auto* const suffix : {"-shm", "-wal", ""}) {
        const auto from = path(file) += suffix;
        const auto destination = path(damaged) += suffix;

        (void)remove(destination);

        if (exists(from)) {
            std::filesystem::rename(from, destination);
        }
    }

    return damaged;
}

} // namespace

namespace db {

Database::Transaction::Transaction(Database& database)
    : m_database(&database) {
    m_database->execute("BEGIN");
}

Database::Transaction::~Transaction() {
    if (!m_committed) {
        roll_back(m_database->m_connection.get());
    }
}

void Database::Transaction::commit() {
    if (m_committed) {
        throw logic_error("Cannot commit a transaction that was committed already");
    }

    m_database->execute("COMMIT");
    m_committed = true;
}

Database::Database(const path& file, string_view schema)
    : m_connection(open_connection(file)) {
    // Changes are written to a log beside the database before the database
    // itself, as the Python node's are, which makes each of the many small
    // transactions the node writes quicker.
    execute("PRAGMA journal_mode = WAL");
    // The log is synced when it is copied to the database, not at each
    // commit. A power cut may undo the last commits, but cannot corrupt the
    // database.
    execute("PRAGMA synchronous = NORMAL");

    Transaction transaction(*this);

    execute(schema);
    transaction.commit();
}

Database Database::open_or_replace(const path& file, string_view schema) {
    try {
        return {file, schema};
    } catch (const DamagedError& error) {
        lWarn << "The database is damaged:" << error.what();
    }

    const auto damaged = set_aside(file);

    lWarn << "Starting a new database, with the damaged one kept as" << damaged.string();
    return {file, schema};
}

void Database::execute(string_view sql) {
    // SQLite reads the statements up to a null character, which a
    // string_view may not end with.
    const string statements(sql);
    const auto result =
        sqlite3_exec(m_connection.get(), statements.c_str(), nullptr, nullptr, nullptr);

    assert_sqlite3(SQLITE_OK == result, m_connection.get(),
                   string("Cannot run SQL on ") + sqlite3_db_filename(m_connection.get(), "main"));
}

void Database::Closer::operator()(sqlite3* connection) const noexcept {
    // A statement not yet freed keeps the connection open until it is,
    // rather than failing to close it.
    (void)sqlite3_close_v2(connection);
}

} // namespace db
