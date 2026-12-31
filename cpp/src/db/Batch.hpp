#pragma once

#include <cstddef>
#include <functional>
#include <optional>

#include "Database.hpp"

namespace db {

// Keeps what is recorded in one transaction until it is committed, as each
// commit writes whole pages to the disk, however little was recorded. The
// database must outlive this, and have no other Transaction open on it while
// records wait. A crash loses those not committed.
class Batch {
public:
    using Record = std::function<void()>;

    explicit Batch(Database& database);
    ~Batch(); // Commits

    // Runs change, whose changes are kept whole, or undone when it throws,
    // which leaves the records before it. Throws what change does, and
    // SqliteError when SQLite cannot.
    void record(const Record& change);

    // Logs a failure to, and lets go of the records.
    void commit() noexcept;

    // How many times records that waited were lost, by commit() or record().
    [[nodiscard]] std::size_t losses() const noexcept;

    Batch(const Batch&) = delete;
    Batch& operator=(const Batch&) = delete;
    Batch(Batch&&) = delete;
    Batch& operator=(Batch&&) = delete;

private:
    Database* m_database;
    std::optional<Database::Transaction> m_transaction; // While records wait
    std::size_t m_losses = 0;
};

} // namespace db
