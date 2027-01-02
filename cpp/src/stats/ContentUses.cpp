#include "ContentUses.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

#include "db/Database.hpp"
#include "db/Statement.hpp"
#include "storage/Identifier.hpp"
#include "types/Check.hpp"

using db::Database;
using db::Statement;
using stats::ContentUses;
using std::int64_t;
using std::max;
using std::nullopt;
using std::optional;
using std::size_t;
using std::string_view;
using std::uint8_t;
using std::vector;
using storage::Identifier;
using types::Check;

namespace {

using Held = ContentUses::Held;
using Uses = ContentUses::Uses;

// The columns uses_sql and held_sql read, in the order they read them:
// held_sql reads the identifier after the rest.
enum class Column : uint8_t {
    Size,
    LastStored,
    LastRequested,
    Requests,
    ShunnedAt,
    Identifier,
};

// Records content stored: ?1 is its identifier, ?2 its size, and ?3 when.
constexpr string_view stored_sql =
    "INSERT INTO content_uses (identifier, size, last_stored) VALUES (?1, ?2, ?3) "
    "ON CONFLICT (identifier) DO UPDATE SET size = excluded.size, "
    "last_stored = excluded.last_stored";

// Records content asked for: ?1 is its identifier, and ?2 when.
constexpr string_view requested_sql =
    "INSERT INTO content_uses (identifier, last_requested, requests) VALUES (?1, ?2, 1) "
    "ON CONFLICT (identifier) DO UPDATE SET last_requested = excluded.last_requested, "
    "requests = requests + 1";

// Records content no longer held: ?1 is its identifier.
constexpr string_view deleted_sql = "UPDATE content_uses SET size = NULL WHERE identifier = ?1";

// What is known of the content ?1.
constexpr string_view uses_sql = "SELECT size, last_stored, last_requested, requests, shunned_at "
                                 "FROM content_uses WHERE identifier = ?1";

// What is known of each object held, and its identifier.
constexpr string_view held_sql = "SELECT size, last_stored, last_requested, requests, "
                                 "shunned_at, identifier "
                                 "FROM content_uses WHERE size IS NOT NULL";

// Records content shunned, unless it was already: ?1 is its identifier, and ?2
// when.
constexpr string_view shun_sql =
    "INSERT INTO content_uses (identifier, shunned_at) VALUES (?1, ?2) "
    "ON CONFLICT (identifier) DO UPDATE SET shunned_at = excluded.shunned_at "
    "WHERE shunned_at IS NULL";

// The identifier of each object shunned.
constexpr string_view shunned_sql =
    "SELECT identifier FROM content_uses WHERE shunned_at IS NOT NULL";

// A row if the table is there, but was made before it had shunned_at.
constexpr string_view lacks_shunned_at_sql =
    "SELECT 1 FROM sqlite_master WHERE type = 'table' AND name = 'content_uses' "
    "AND NOT EXISTS (SELECT 1 FROM pragma_table_info('content_uses') WHERE name = 'shunned_at')";

constexpr string_view add_shunned_at_sql =
    "ALTER TABLE content_uses ADD COLUMN shunned_at INTEGER";

// Where column is in the row uses_sql reads, as Statement numbers columns.
int place_of(Column column) {
    return static_cast<int>(column);
}

// The size the row statement is on holds, if any.
optional<size_t> optional_size(const Statement& statement) {
    if (statement.is_null(place_of(Column::Size))) {
        return nullopt;
    }

    return static_cast<size_t>(statement.integer(place_of(Column::Size)));
}

// What the row statement is on says is known of its content.
Uses uses_in(const Statement& statement) {
    return Uses{
        optional_size(statement),
        statement.optional_time(place_of(Column::LastStored)),
        statement.optional_time(place_of(Column::LastRequested)),
        statement.integer(place_of(Column::Requests)),
        statement.optional_time(place_of(Column::ShunnedAt)),
    };
}

// Whether the table in database was made before it had shunned_at.
bool lacks_shunned_at(Database& database) {
    return Statement(database, lacks_shunned_at_sql).step();
}

} // namespace

namespace stats {

optional<ContentUses::Clock::time_point> ContentUses::Uses::last_used() const {
    if (!last_requested || !last_stored) {
        return last_requested ? last_requested : last_stored;
    }

    return max(*last_requested, *last_stored);
}

ContentUses::ContentUses(Database& database, ClockFunction clock)
    : m_database(&database)
    , m_clock(Check::present(std::move(clock), "The clock of ContentUses")) {
    // The schema leaves a table that is there already as it is.
    if (lacks_shunned_at(*m_database)) {
        m_database->execute(add_shunned_at_sql);
    }
}

void ContentUses::record_stored(const Identifier& identifier, size_t size) {
    Statement statement(*m_database, stored_sql);

    statement.bind(identifier.to_string()).bind(static_cast<int64_t>(size));
    statement.bind(m_clock());
    statement.run();
}

void ContentUses::record_requested(const Identifier& identifier) {
    Statement statement(*m_database, requested_sql);

    statement.bind(identifier.to_string()).bind(m_clock());
    statement.run();
}

void ContentUses::record_deleted(const Identifier& identifier) {
    Statement statement(*m_database, deleted_sql);

    statement.bind(identifier.to_string());
    statement.run();
}

void ContentUses::record_shunned(const Identifier& identifier) {
    Statement statement(*m_database, shun_sql);

    statement.bind(identifier.to_string()).bind(m_clock());
    statement.run();
}

optional<Uses> ContentUses::uses(const Identifier& identifier) const {
    Statement statement(*m_database, uses_sql);

    statement.bind(identifier.to_string());

    if (!statement.step()) {
        return nullopt;
    }

    return uses_in(statement);
}

vector<Held> ContentUses::held() const {
    Statement statement(*m_database, held_sql);
    vector<Held> held;

    while (statement.step()) {
        auto identifier = Identifier::parse(statement.text(place_of(Column::Identifier)));

        held.push_back({std::move(identifier), uses_in(statement)});
    }

    return held;
}

vector<Identifier> ContentUses::shunned() const {
    Statement statement(*m_database, shunned_sql);
    vector<Identifier> shunned;

    while (statement.step()) {
        shunned.push_back(Identifier::parse(statement.text(0)));
    }

    return shunned;
}

} // namespace stats
