#include "PeerSearch.hpp"

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>

#include "AnsweredList.hpp"
#include "PeerSession.hpp"
#include "http/ApiPaths.hpp"
#include "http/HeaderNames.hpp"
#include "http/Methods.hpp"
#include "http/Request.hpp"
#include "logger/Logger.hpp"
#include "msg/Channel.hpp"
#include "protocol/SearchResults.hpp"
#include "storage/HashPrefix.hpp"
#include "storage/Identifier.hpp"
#include "storage/SearchAnswered.hpp"
#include "types/Check.hpp"
#include "types/SharedSettings.hpp"

using http::get_method;
using http::Request;
using http::search_path_prefix;
using http::search_relays_header;
using msg::Channel;
using peer::AnsweredList;
using peer::PeerSearch;
using peer::PeerSession;
using protocol::SearchResults;
using std::back_inserter;
using std::copy_if;
using std::min;
using std::nullopt;
using std::optional;
using std::scoped_lock;
using std::shared_ptr;
using std::size_t;
using std::string;
using std::to_string;
using storage::HashPrefix;
using storage::Identifier;
using storage::SearchAnswered;
using types::broadcast_hold_setting;
using types::Check;
using types::retry_after_setting;
using types::search_passes_setting;

namespace {

using Milliseconds = PeerSearch::Milliseconds;
using Sessions = PeerSearch::Sessions;

// The fewest passes a search makes, as the Python node allows: each after
// the first asks every peer again, which may have found more meanwhile.
constexpr size_t least_passes = 2;

// settings, once checked. Throws invalid_argument, naming the setting, for
// one the Python node refuses.
PeerSearch::Settings checked(const PeerSearch::Settings& settings) {
    (void)Check::at_least(settings.passes, least_passes, search_passes_setting);
    (void)Check::at_least(settings.pass_interval_ms, Milliseconds::zero(),
                          retry_after_setting);
    (void)Check::positive(settings.hold_ms, broadcast_hold_setting);
    return settings;
}

// The sessions of sessions to ask for prefix, as PeerSession::open_by_best_match() ranks
// them, but the one with asker.
Sessions to_ask(const Sessions& sessions, const HashPrefix& prefix,
                const optional<Identifier>& asker) {
    const auto ranked = PeerSession::open_by_best_match(sessions, prefix);
    Sessions asked;

    copy_if(ranked.begin(), ranked.end(), back_inserter(asked),
            [&asker](const shared_ptr<PeerSession>& session) {
        return session->node_id() != asker;
    });
    return asked;
}

// The search for prefix, telling the peer it may pass it on relays times
// more.
Request search_request(const HashPrefix& prefix, size_t relays) {
    auto request = Request::make(get_method, string(search_path_prefix) + prefix.to_string());

    request.headers().set(search_relays_header, to_string(relays));
    return request;
}

// Asks session's peer for prefix, telling it it may pass the search on
// relays times more, and posts what it answered, unless it named nothing.
void ask(PeerSession& session, const HashPrefix& prefix, size_t relays,
         size_t max_decompressed_list_bytes) {
    const auto answer = session.try_ask(search_request(prefix, relays));

    if (!answer) {
        return;
    }

    const auto named = AnsweredList::read<SearchResults>(
        *answer, max_decompressed_list_bytes, SearchResults::kind, session.description());

    if (!named || named->results().empty()) {
        return;
    }

    Channel::post(SearchAnswered{prefix, session.node_id(), named->results()});
}

} // namespace

namespace peer {

PeerSearch::PeerSearch(const Settings& settings, ClockFunction clock)
    : m_settings(checked(settings))
    , m_clock(Check::present(std::move(clock), "The clock of a search of the peers")) {}

bool PeerSearch::start(const HashPrefix& prefix, const optional<Asker>& asker) {
    const auto& key = prefix.to_string();
    optional<Identifier> asked_by;
    auto relays = m_settings.relays;

    if (asker) {
        relays = min(asker->relays, relays);

        if (0 == relays) {
            lDebug << "Not passing on the search of" << asker->node.to_string() << "for" << key;
            return false;
        }

        --relays;
        asked_by = asker->node;
    }

    const scoped_lock lock(m_mutex);
    const auto now = m_clock();

    if (0 != m_searches.count(key) || m_held_off.is_held(key, now)) {
        lDebug << "Not searching the peers for" << key << "again so soon";
        return false;
    }

    m_searches.emplace(key, Search{prefix, std::move(asked_by), relays, 1, now});
    lDebug << "Searching the peers for" << key;
    return true;
}

optional<PeerSearch::Clock::time_point> PeerSearch::make_passes(const Sessions& sessions) {
    while (const auto pass = _take_due()) {
        for (const auto& session : to_ask(sessions, pass->prefix, pass->asker)) {
            ask(*session, pass->prefix, pass->relays, m_settings.max_decompressed_list_bytes);
        }

        _finish_pass(*pass);
    }

    return _next_due();
}

// Takes the pass due soonest of those due now, so that no other thread
// makes it too: nothing when none is due.
optional<PeerSearch::Pass> PeerSearch::_take_due() {
    const scoped_lock lock(m_mutex);
    const auto now = m_clock();
    auto soonest = Clock::time_point::max();
    Search* taken = nullptr;

    for (auto& entry : m_searches) {
        const auto due = entry.second.due.value_or(Clock::time_point::max());

        if (due <= now && due < soonest) {
            soonest = due;
            taken = &entry.second;
        }
    }

    if (nullptr == taken) {
        return nullopt;
    }

    taken->due.reset();
    return Pass{taken->prefix, taken->asker, taken->relays};
}

// Readies the next pass of the search pass was made for, or after its last,
// ends it, holding off another for its prefix. Nothing else ends a search, so
// it is still under way.
void PeerSearch::_finish_pass(const Pass& pass) {
    const auto key = pass.prefix.to_string();
    const scoped_lock lock(m_mutex);
    auto& search = m_searches.at(key);

    if (search.pass < m_settings.passes) {
        ++search.pass;
        search.due = m_clock() + m_settings.pass_interval_ms;
        return;
    }

    m_searches.erase(key);
    m_held_off.hold(key, m_clock(), m_settings.hold_ms);
    lDebug << "Searched the peers for" << key;
}

// When the next pass of a search is due: nothing when none waits for one.
optional<PeerSearch::Clock::time_point> PeerSearch::_next_due() {
    const scoped_lock lock(m_mutex);
    optional<Clock::time_point> next;

    for (const auto& entry : m_searches) {
        const auto& due = entry.second.due;

        if (due && (!next || due < next)) {
            next = due;
        }
    }

    return next;
}

} // namespace peer
