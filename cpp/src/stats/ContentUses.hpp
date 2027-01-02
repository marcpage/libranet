#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string_view>
#include <vector>

#include "db/Database.hpp"
#include "storage/Identifier.hpp"

namespace stats {

// How each object stored or asked for is used, in a table of a database that
// must outlive this. Used from one thread.
class ContentUses {
public:
    using Clock = std::chrono::system_clock;
    using ClockFunction = std::function<Clock::time_point()>;

    // NOLINTBEGIN(*-non-private-member-variables-in-classes)
    struct Uses {
        std::optional<std::size_t> size; // As stored; none unless held
        std::optional<Clock::time_point> last_stored;
        std::optional<Clock::time_point> last_requested;
        std::int64_t requests = 0;
        std::optional<Clock::time_point> shunned_at;

        // When it was last asked for or stored, whichever was later.
        [[nodiscard]] std::optional<Clock::time_point> last_used() const;
    };
    // NOLINTEND(*-non-private-member-variables-in-classes)

    struct Held {
        storage::Identifier identifier;
        Uses uses;
    };

    // Times are milliseconds since the Unix epoch.
    static constexpr std::string_view schema = "CREATE TABLE IF NOT EXISTS content_uses ("
                                               "identifier TEXT NOT NULL PRIMARY KEY, "
                                               "size INTEGER, "
                                               "last_stored INTEGER, "
                                               "last_requested INTEGER, "
                                               "requests INTEGER NOT NULL DEFAULT 0, "
                                               "shunned_at INTEGER)";

    // Adds shunned_at to a table made before it had one. Throws
    // std::invalid_argument for no clock, and db::SqliteError when SQLite
    // cannot add it.
    explicit ContentUses(db::Database& database, ClockFunction clock = &Clock::now);

    // Each throws db::SqliteError when SQLite cannot record it.
    void record_stored(const storage::Identifier& identifier, std::size_t size);
    void record_requested(const storage::Identifier& identifier);
    // What else is known of it is kept.
    void record_deleted(const storage::Identifier& identifier);
    // Whether or not it is known. Content shunned already keeps the time it
    // was first shunned.
    void record_shunned(const storage::Identifier& identifier);

    // Each throws db::SqliteError when SQLite cannot read it.
    [[nodiscard]] std::optional<Uses> uses(const storage::Identifier& identifier) const;
    // In no particular order.
    [[nodiscard]] std::vector<Held> held() const;
    // In no particular order.
    [[nodiscard]] std::vector<storage::Identifier> shunned() const;

private:
    db::Database* m_database;
    ClockFunction m_clock;
};

} // namespace stats
