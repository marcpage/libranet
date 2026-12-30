#include "Batch.hpp"

#include <exception>

#include "Database.hpp"
#include "logger/Logger.hpp"

using std::exception;

namespace db {

Batch::Batch(Database& database)
    : m_database(&database) {}

Batch::~Batch() {
    commit();
}

void Batch::record(const Record& change) {
    if (!m_transaction) {
        m_transaction.emplace(*m_database);
    }

    m_database->execute("SAVEPOINT record");

    try {
        change();
        m_database->execute("RELEASE record");
    } catch (...) {
        try {
            m_database->execute("ROLLBACK TO record; RELEASE record");
        } catch (const SqliteError& error) {
            // SQLite ends the transaction itself on some errors, such as a
            // full disk, and the next record needs one that is open.
            lErr << "Lost the records not yet committed:" << error.what();
            m_transaction.reset();
        }

        throw;
    }
}

void Batch::commit() noexcept {
    if (!m_transaction) {
        return;
    }

    try {
        m_transaction->commit();
    } catch (const exception& error) {
        lErr << "Lost the records not yet committed:" << error.what();
    }

    m_transaction.reset();
}

} // namespace db
