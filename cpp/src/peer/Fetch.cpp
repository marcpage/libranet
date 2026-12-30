#include "Fetch.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "DataPath.hpp"
#include "PeerSession.hpp"
#include "http/HeaderNames.hpp"
#include "http/Headers.hpp"
#include "http/Response.hpp"
#include "http/ResponseCode.hpp"
#include "logger/Logger.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"
#include "storage/Received.hpp"
#include "types/Check.hpp"
#include "types/Converter.hpp"
#include "types/SharedSettings.hpp"

using http::Headers;
using http::Response;
using http::ResponseCode;
using http::retry_after_header;
using peer::DataPath;
using peer::Fetch;
using peer::PeerSession;
using std::exception;
using std::function;
using std::get;
using std::get_if;
using std::invalid_argument;
using std::make_shared;
using std::map;
using std::max;
using std::min;
using std::nullopt;
using std::optional;
using std::out_of_range;
using std::scoped_lock;
using std::set;
using std::size_t;
using std::string;
using std::uint64_t;
using std::variant;
using std::vector;
using std::chrono::hours;
using storage::IDataSource;
using storage::Identifier;
using storage::Received;
using storage::store_received;
using types::Check;
using types::Converter;
using types::failed_hold_setting;
using types::retry_after_setting;
using types::search_passes_setting;

namespace {

using Clock = Fetch::Clock;
using Milliseconds = Fetch::Milliseconds;
using Session = Fetch::Session;

// The longest a peer's Retry-After holds it off: a search is over well
// within it, and a longer one could overflow a time.
constexpr std::chrono::seconds longest_retry_after_seconds = hours(24);

// Calls end as it goes, however the scope it is in ends.
class RunAtScopeExit {
public:
    explicit RunAtScopeExit(function<void()> end)
        : m_end(std::move(end)) {}
    // A destructor may not throw, and what end failed to do cannot be done
    // after, so then nothing is safe but to end the program.
    ~RunAtScopeExit() {
        try {
            m_end();
        } catch (const exception& error) {
            lFatal << "Could not end a search:" << error.what();
        }
    }

    RunAtScopeExit(const RunAtScopeExit&) = delete;
    RunAtScopeExit& operator=(const RunAtScopeExit&) = delete;
    RunAtScopeExit(RunAtScopeExit&&) = delete;
    RunAtScopeExit& operator=(RunAtScopeExit&&) = delete;

private:
    function<void()> m_end;
};

// settings, once checked, as the Python node checks them.
Fetch::Settings checked(const Fetch::Settings& settings) {
    (void)Check::at_least(settings.passes, size_t{2}, search_passes_setting);
    (void)Check::at_least(settings.retry_after_ms, Milliseconds::zero(),
                          retry_after_setting);

    // In floating point, so that many passes cannot overflow it.
    const auto passes_after_first = static_cast<double>(settings.passes - 1);
    const auto longest_search_ms = settings.retry_after_ms * passes_after_first;

    if (settings.failed_search_hold_ms <= longest_search_ms) {
        throw invalid_argument(string(failed_hold_setting)
                               + " is not longer than a search may last: "
                               + search_passes_setting + " less one, times "
                               + retry_after_setting);
    }

    return settings;
}

// How long answer's Retry-After asks it be left, when it gives a number of
// seconds (HttpApi §5.2), and no longer than longest_retry_after_seconds.
// Nothing for none, or for the HTTP date RFC 9110 §10.2.3 also allows, as the
// Python node reads it, which is logged as session's node's.
optional<Milliseconds> retry_after_of(const Response& answer, const PeerSession& session) {
    const auto header = answer.headers().get(retry_after_header);

    if (!header) {
        return nullopt;
    }

    try {
        const auto seconds =
            Converter::parse_decimal<uint64_t>(Headers::trim_whitespace(*header));

        if (seconds < static_cast<uint64_t>(longest_retry_after_seconds.count())) {
            return std::chrono::seconds(seconds);
        }
    } catch (const invalid_argument& error) {
        lDebug << "Ignoring the Retry-After from" << session.description() + ":" << error.what();
        return nullopt;
    } catch (const out_of_range&) {
        return longest_retry_after_seconds;
    }

    return longest_retry_after_seconds;
}

// Whether answer, from session's node, is identifier's content, as it is or
// once decompressed to no more than limit bytes. When it is, store keeps it
// as it came, and it is posted as stored from that node, unless store held
// it already.
bool store_if_content(const IDataSource& store, const Identifier& identifier,
                      const PeerSession& session, const Response& answer, size_t limit) {
    if (ResponseCode::Status::Ok != answer.code().status()) {
        return false;
    }

    const auto body = Converter::bytes_of(answer.body());

    if (Received::WrongContent
        == store_received(store, identifier, body, limit, session.node_id())) {
        lInfo << session.address().to_string() << "sent what is not" << identifier.to_string();
        return false;
    }

    return true;
}

} // namespace

namespace peer {

// A search for one object, and how far it has gone (HighLevelDesign §4.7).
// Each pass asks each peer in turn, best match first, but one that did not
// send the object until the Retry-After it gave has passed. One that
// answered 404 is not looking for the object, so it is not asked again. The
// next pass begins once each other may be asked again, but waits no longer
// than this node's own Retry-After.
class Fetch::Search {
public:
    Search(Identifier identifier, IDataSource::Ptr store, const Fetch::Settings& settings,
           Fetch::ClockFunction clock)
        : m_identifier(std::move(identifier))
        , m_store(std::move(store))
        , m_settings(settings)
        , m_clock(std::move(clock)) {}

    [[nodiscard]] const Identifier& identifier() const noexcept;
    // The peer this pass asks next, of peers, best first; nothing once it
    // has asked or passed over each. One not due yet is passed over, as is
    // one that answered 404.
    [[nodiscard]] Session next_peer(const vector<Session>& peers, Clock::time_point now);
    // Asks session's node for the object; whether it sent it, now kept.
    [[nodiscard]] bool ask(PeerSession& session);
    [[nodiscard]] bool is_last_pass() const noexcept;
    // Starts the next pass over peers, and gives when it may ask its first
    // peer.
    [[nodiscard]] Clock::time_point start_next_pass(const vector<Session>& peers,
                                                    Clock::time_point now);
    // Whether it has asked any peer, whose own search may start it again.
    [[nodiscard]] bool has_asked() const noexcept;

private:
    Identifier m_identifier;
    IDataSource::Ptr m_store;
    Fetch::Settings m_settings;
    Fetch::ClockFunction m_clock;
    size_t m_pass{1}; // Counting from 1
    size_t m_ask_count{0};
    set<string> m_handled_this_pass;               // This pass's, asked or passed over, by node id
    map<string, Clock::time_point> m_ask_again_at; // When each may be asked again, by node id
    set<string> m_not_looking;                     // Those that answered 404, by node id
};

const Identifier& Fetch::Search::identifier() const noexcept {
    return m_identifier;
}

Session Fetch::Search::next_peer(const vector<Session>& peers, Clock::time_point now) {
    for (const auto& session : peers) {
        auto node_id = session->node_id().to_string();
        const auto due = m_ask_again_at.find(node_id);

        if (0 != m_not_looking.count(node_id)) {
            continue;
        }

        if (!m_handled_this_pass.insert(std::move(node_id)).second) {
            continue;
        }

        if (due == m_ask_again_at.end() || due->second <= now) {
            ++m_ask_count;
            return session;
        }
    }

    return nullptr;
}

bool Fetch::Search::ask(PeerSession& session) {
    const auto answer = session.try_ask(DataPath::get(m_identifier));

    if (answer
        && store_if_content(*m_store, m_identifier, session, *answer,
                            m_settings.max_decompressed_content_bytes)) {
        return true;
    }

    if (answer && ResponseCode::Status::NotFound == answer->code().status()) {
        m_not_looking.insert(session.node_id().to_string());
        return false;
    }

    const auto retry_after_ms = answer ? retry_after_of(*answer, session) : nullopt;

    m_ask_again_at[session.node_id().to_string()] =
        m_clock() + retry_after_ms.value_or(m_settings.retry_after_ms);
    return false;
}

bool Fetch::Search::is_last_pass() const noexcept {
    return m_pass >= m_settings.passes;
}

Clock::time_point Fetch::Search::start_next_pass(const vector<Session>& peers,
                                                 Clock::time_point now) {
    auto resume = now;

    ++m_pass;
    m_handled_this_pass.clear();

    for (const auto& session : peers) {
        const auto due = m_ask_again_at.find(session->node_id().to_string());

        if (due != m_ask_again_at.end()) {
            resume = max(resume, due->second);
        }
    }

    return min(resume, now + m_settings.retry_after_ms);
}

bool Fetch::Search::has_asked() const noexcept {
    return m_ask_count > 0;
}

Fetch::Fetch(IDataSource::Ptr store, Peers peers, const Settings& settings,
             ClockFunction clock)
    : m_store(Check::present(std::move(store), "A fetch's store"))
    , m_peers(Check::present(std::move(peers), "A fetch's peers"))
    , m_settings(checked(settings))
    , m_clock(Check::present(std::move(clock), "A fetch's clock")) {}

Fetch::Outcome Fetch::fetch(const Identifier& identifier) {
    const auto started = _start(identifier);

    if (const auto* const refused = get_if<Outcome>(&started)) {
        return *refused;
    }

    auto outcome = Outcome::Stopped;
    // However the search ends, a new one may start after it. One that waits
    // may be carried on by another thread already.
    const RunAtScopeExit ended([this, &identifier, &outcome] {
        if (Outcome::Waiting != outcome) {
            _end(identifier);
        }
    });

    outcome = _search(get<SearchPtr>(started));
    return outcome;
}

vector<Identifier> Fetch::take_due() {
    const scoped_lock lock(m_mutex);
    vector<Identifier> due;

    if (m_stopped) {
        return due;
    }

    const auto first_not_due = m_waiting.upper_bound(m_clock());

    for (auto entry = m_waiting.begin(); entry != first_not_due;
         entry = m_waiting.erase(entry)) {
        const auto& identifier = entry->second->identifier();

        due.push_back(identifier);
        m_due.emplace(identifier.to_string(), entry->second);
    }

    return due;
}

bool Fetch::is_held_off(const Identifier& identifier) const {
    const scoped_lock lock(m_mutex);

    return m_held_off.is_held(identifier.to_string(), m_clock());
}

void Fetch::stop() {
    const scoped_lock lock(m_mutex);

    m_stopped = true;
}

// The search for identifier to carry on: the one due, or a new one, now marked
// under way; or, when there is neither, why not.
variant<Fetch::Outcome, Fetch::SearchPtr> Fetch::_start(const Identifier& identifier) {
    const scoped_lock lock(m_mutex);
    auto key = identifier.to_string();

    if (m_stopped) {
        return Outcome::Stopped;
    }

    if (const auto due = m_due.find(key); due != m_due.end()) {
        auto search = std::move(due->second);

        m_due.erase(due);
        return search;
    }

    if (m_held_off.is_held(key, m_clock())) {
        lDebug << "Not searching for" << key << "yet: the last search found nothing";
        return Outcome::HeldOff;
    }

    if (0 != m_searches_under_way.count(key)) {
        return Outcome::Searching;
    }

    auto search = make_shared<Search>(identifier, m_store, m_settings, m_clock);

    m_searches_under_way.insert(std::move(key));
    return search;
}

// Asks the peers for the content search seeks, pass after pass, until one
// sends it, the node comes to hold it, the next pass is not due yet, the last
// pass ends, or stop() is called.
Fetch::Outcome Fetch::_search(const SearchPtr& search) {
    const auto& identifier = search->identifier();

    while (!_is_stopped()) {
        if (m_store->has(identifier)) {
            return Outcome::Found;
        }

        const auto peers = PeerSession::open_by_best_match(m_peers(), identifier);
        const auto now = m_clock();

        if (const auto session = search->next_peer(peers, now)) {
            if (search->ask(*session)) {
                return Outcome::Found;
            }

            continue;
        }

        if (search->is_last_pass()) {
            // One that asked no peer set off no search of theirs, which
            // could start it again.
            if (search->has_asked()) {
                _hold_off(identifier);
            }

            return Outcome::NotFound;
        }

        const auto resume = search->start_next_pass(peers, now);

        if (resume > now) {
            _wait(search, resume);
            return Outcome::Waiting;
        }
    }

    return Outcome::Stopped;
}

bool Fetch::_is_stopped() const {
    const scoped_lock lock(m_mutex);

    return m_stopped;
}

// Keeps search until take_due() gives it, once it is until.
void Fetch::_wait(const SearchPtr& search, Clock::time_point until) {
    const scoped_lock lock(m_mutex);

    m_waiting.emplace(until, search);
}

// Holds off a new search for identifier for the failed search hold.
void Fetch::_hold_off(const Identifier& identifier) {
    const scoped_lock lock(m_mutex);

    m_held_off.hold(identifier.to_string(), m_clock(), m_settings.failed_search_hold_ms);
}

// Lets a new search for identifier start, as this one has ended.
void Fetch::_end(const Identifier& identifier) {
    const scoped_lock lock(m_mutex);

    m_searches_under_way.erase(identifier.to_string());
}

} // namespace peer
