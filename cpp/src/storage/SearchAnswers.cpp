#include "SearchAnswers.hpp"

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <mutex>
#include <optional>
#include <utility>
#include <vector>

#include "HashPrefix.hpp"
#include "Identifier.hpp"
#include "ShunnedContent.hpp"
#include "types/Check.hpp"
#include "types/SharedSettings.hpp"

using std::equal;
using std::make_move_iterator;
using std::min;
using std::nullopt;
using std::optional;
using std::remove_if;
using std::scoped_lock;
using std::size_t;
using std::sort;
using std::unique;
using std::vector;
using storage::HashPrefix;
using storage::Identifier;
using storage::SearchAnswers;
using storage::ShunnedContent;
using types::Check;
using types::search_cache_ttl_setting;

namespace {

// The fewest leading bits a match for prefix shares with it: min_bits, or
// all of a shorter prefix (HttpApi §6).
size_t min_matching_bits(const HashPrefix& prefix, size_t min_bits) {
    return min(min_bits, prefix.bits());
}

// Whether an answer that last changed at changed_at is still kept at now.
bool is_fresh(SearchAnswers::Clock::time_point changed_at,
              SearchAnswers::Clock::time_point now,
              SearchAnswers::Milliseconds ttl_ms) {
    return now - changed_at < ttl_ms;
}

// identifiers, the best match for prefix first, each once, and no more than
// most of them.
vector<Identifier> ranked(const HashPrefix& prefix,
                          vector<Identifier> identifiers, size_t most) {
    sort(identifiers.begin(), identifiers.end(),
         [&prefix](const auto& left, const auto& right) {
        return prefix.is_better_match(left, right);
    });
    identifiers.erase(unique(identifiers.begin(), identifiers.end()), identifiers.end());

    if (identifiers.size() > most) {
        identifiers.resize(most);
    }

    return identifiers;
}

// identifiers, less those that share fewer than min_bits_shared leading
// bits with prefix.
vector<Identifier> matching(const HashPrefix& prefix,
                            vector<Identifier> identifiers,
                            size_t min_bits_shared) {
    const auto too_few_bits = [&prefix, min_bits_shared](const Identifier& identifier) {
        return prefix.matching_bits(identifier) < min_bits_shared;
    };

    identifiers.erase(remove_if(identifiers.begin(), identifiers.end(), too_few_bits),
                      identifiers.end());
    return identifiers;
}

// Takes out of identifiers each that shunned names, if there is a list.
void leave_out_shunned(vector<Identifier>& identifiers, const ShunnedContent::Ptr& shunned) {
    if (!shunned) {
        return;
    }

    identifiers.erase(remove_if(identifiers.begin(), identifiers.end(),
                                [&shunned](const Identifier& identifier) {
        return shunned->includes(identifier);
    }),
                      identifiers.end());
}

// What the node holds, as find_held lists it, that shares min_bits_shared
// leading bits with prefix.
vector<Identifier> find_held_matching(const SearchAnswers::FindHeld& find_held,
                                      const HashPrefix& prefix,
                                      size_t min_bits_shared) {
    vector<Identifier> found;

    for (const auto& scanned_prefix : prefix.prefixes_covering(min_bits_shared)) {
        auto listed = find_held(scanned_prefix);

        found.insert(found.end(), make_move_iterator(listed.begin()),
                     make_move_iterator(listed.end()));
    }

    return matching(prefix, std::move(found), min_bits_shared);
}

} // namespace

namespace storage {

SearchAnswers::SearchAnswers(FindHeld find_held, size_t min_bits, Milliseconds ttl_ms,
                             ClockFunction clock, size_t max_identifiers,
                             ShunnedContent::Ptr shunned)
    : m_find_held(Check::present(std::move(find_held), "The search of what the node holds"))
    , m_min_bits(min_bits)
    , m_ttl_ms(Check::positive(ttl_ms, search_cache_ttl_setting))
    , m_clock(Check::present(std::move(clock), "The clock of SearchAnswers"))
    , m_max_identifiers(max_identifiers)
    , m_shunned(std::move(shunned)) {}

vector<Identifier> SearchAnswers::answer(const HashPrefix& prefix) {
    auto kept = _find_kept(prefix);

    if (kept) {
        return std::move(*kept);
    }

    return answer_afresh(prefix);
}

vector<Identifier> SearchAnswers::answer_afresh(const HashPrefix& prefix) {
    return _merge(prefix,
                  find_held_matching(m_find_held, prefix, min_matching_bits(prefix, m_min_bits)));
}

void SearchAnswers::add(const HashPrefix& prefix, const vector<Identifier>& named) {
    // Made first, when none is kept.
    (void)answer(prefix);
    (void)_merge(prefix, matching(prefix, named, min_matching_bits(prefix, m_min_bits)));
}

// The answer kept for prefix, if it is still fresh, less what has been
// shunned since.
optional<vector<Identifier>> SearchAnswers::_find_kept(const HashPrefix& prefix) {
    const auto now = m_clock();
    const scoped_lock lock(m_mutex);
    const auto kept = m_answers.find(prefix.to_string());

    if (kept == m_answers.end() || !is_fresh(kept->second.changed_at, now, m_ttl_ms)) {
        return nullopt;
    }

    leave_out_shunned(kept->second.identifiers, m_shunned);
    return kept->second.identifiers;
}

// Adds found, which all match prefix, to the answer kept for prefix, or
// keeps them as its answer when none is fresh, and gives the answer. It
// changes, and is kept from now, only when it names more or better. What is
// shunned is left out of both first, so that losing it is no such change.
vector<Identifier> SearchAnswers::_merge(const HashPrefix& prefix,
                                         vector<Identifier> found) {
    leave_out_shunned(found, m_shunned);

    const auto now = m_clock();
    const scoped_lock lock(m_mutex);

    _sweep(now);

    const auto& key = prefix.to_string();
    const auto kept = m_answers.find(key);
    const bool is_kept =
        kept != m_answers.end() && is_fresh(kept->second.changed_at, now, m_ttl_ms);

    if (is_kept) {
        leave_out_shunned(kept->second.identifiers, m_shunned);
        found.insert(found.end(), kept->second.identifiers.begin(),
                     kept->second.identifiers.end());
    }

    auto merged = ranked(prefix, std::move(found), m_max_identifiers);

    if (!is_kept
        || !equal(merged.begin(), merged.end(), kept->second.identifiers.begin(),
                  kept->second.identifiers.end())) {
        m_answers.insert_or_assign(key, Answer{merged, now});
    }

    return merged;
}

// Lets go of the answers no longer fresh, at most once each ttl, so that
// none is held more than twice as long as it is kept. The caller holds
// m_mutex.
void SearchAnswers::_sweep(Clock::time_point now) {
    if (now - m_last_sweep < m_ttl_ms) {
        return;
    }

    for (auto kept = m_answers.begin(); kept != m_answers.end();) {
        if (is_fresh(kept->second.changed_at, now, m_ttl_ms)) {
            ++kept;
        } else {
            kept = m_answers.erase(kept);
        }
    }

    m_last_sweep = now;
}

} // namespace storage
