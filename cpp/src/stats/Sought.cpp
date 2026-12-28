#include "Sought.hpp"

#include <chrono>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "db/Database.hpp"
#include "db/Statement.hpp"
#include "protocol/SeekList.hpp"
#include "storage/HashPrefix.hpp"
#include "storage/Identifier.hpp"
#include "types/Check.hpp"
#include "types/SharedSettings.hpp"

using db::Database;
using db::Statement;
using protocol::SeekList;
using stats::Sought;
using std::string;
using std::string_view;
using std::vector;
using storage::HashPrefix;
using storage::Identifier;
using types::Check;
using types::seek_entry_ttl_setting;

namespace {

using Clock = Sought::Clock;

// The kinds of entry, as the seek list's keys name them (HttpApi §10.7.1).
constexpr string_view data_kind = "data";
constexpr string_view search_kind = "search";

// Whether the entry ?2 of kind ?1 was last sought after ?3, and so is
// listed.
constexpr string_view listed_sql =
    "SELECT 1 FROM sought WHERE kind = ?1 AND value = ?2 AND sought_at > ?3";

// Seeks the entry ?2 of kind ?1 from ?3.
constexpr string_view seek_sql =
    "INSERT INTO sought (kind, value, sought_at) VALUES (?1, ?2, ?3) "
    "ON CONFLICT (kind, value) DO UPDATE SET sought_at = excluded.sought_at";

// Seeks the entry ?2 of kind ?1 no more.
constexpr string_view found_sql = "DELETE FROM sought WHERE kind = ?1 AND value = ?2";

// Forgets each entry last sought at ?1 or before.
constexpr string_view expire_sql = "DELETE FROM sought WHERE sought_at <= ?1";

// The entries of kind ?1 last sought after ?2, the most recently first.
constexpr string_view entries_sql = "SELECT value FROM sought WHERE kind = ?1 AND sought_at > ?2 "
                                    "ORDER BY sought_at DESC, value";

// When an entry last sought then, or before, is no longer listed at now:
// entry_ttl_ms before it.
Clock::time_point cutoff_of(Clock::time_point now, Sought::Milliseconds entry_ttl_ms) {
    return now - entry_ttl_ms;
}

// Whether the entry value of kind was last sought after cutoff, and so is
// listed.
bool listed(Database& database, string_view kind, string_view value, Clock::time_point cutoff) {
    Statement statement(database, listed_sql);

    statement.bind(kind).bind(value).bind(cutoff);
    return statement.step();
}

// Seeks the entry value of kind from now, and says whether it was not
// listed before.
bool seek_entry(Database& database, string_view kind, string_view value, Clock::time_point now,
                Sought::Milliseconds entry_ttl_ms) {
    const auto was_listed = listed(database, kind, value, cutoff_of(now, entry_ttl_ms));
    Statement statement(database, seek_sql);

    statement.bind(kind).bind(value).bind(now);
    statement.run();
    return !was_listed;
}

// The entries of kind last sought after cutoff, the most recently first,
// each read from its text with parse.
template<typename Entry, typename Parse>
vector<Entry> entries_of(Database& database, string_view kind, Clock::time_point cutoff,
                         Parse parse) {
    Statement statement(database, entries_sql);
    vector<Entry> entries;

    statement.bind(kind).bind(cutoff);

    while (statement.step()) {
        entries.push_back(parse(statement.text(0)));
    }

    return entries;
}

} // namespace

namespace stats {

Sought::Sought(Database& database, Milliseconds entry_ttl_ms, ClockFunction clock)
    : m_database(&database)
    , m_entry_ttl_ms(Check::positive(entry_ttl_ms, seek_entry_ttl_setting))
    , m_clock(Check::present(std::move(clock), "The clock of Sought")) {}

bool Sought::record_sought(const Identifier& identifier) {
    return seek_entry(*m_database, data_kind, identifier.to_string(), m_clock(), m_entry_ttl_ms);
}

bool Sought::record_sought(const HashPrefix& prefix) {
    return seek_entry(*m_database, search_kind, prefix.to_string(), m_clock(), m_entry_ttl_ms);
}

bool Sought::record_found(const Identifier& identifier) {
    const auto value = identifier.to_string();
    const auto was_listed = listed(*m_database, data_kind, value,
                                   cutoff_of(m_clock(), m_entry_ttl_ms));
    Statement statement(*m_database, found_sql);

    statement.bind(data_kind).bind(value);
    statement.run();
    return was_listed;
}

void Sought::forget_expired() {
    Statement statement(*m_database, expire_sql);

    statement.bind(cutoff_of(m_clock(), m_entry_ttl_ms));
    statement.run();
}

SeekList Sought::seek_list() const {
    const auto cutoff = cutoff_of(m_clock(), m_entry_ttl_ms);
    auto data = entries_of<Identifier>(*m_database, data_kind, cutoff,
                                       [](const string& text) { return Identifier::parse(text); });
    auto search =
        entries_of<HashPrefix>(*m_database, search_kind, cutoff,
                               [](const string& text) { return HashPrefix::parse(text); });

    return SeekList(std::move(data), std::move(search));
}

} // namespace stats
