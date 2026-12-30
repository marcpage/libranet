#include "Seeker.hpp"

#include <algorithm>
#include <exception>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "Fetch.hpp"
#include "PeerSearch.hpp"
#include "logger/Logger.hpp"
#include "msg/IMessage.hpp"
#include "msg/Message.hpp"
#include "msg/Timer.hpp"
#include "stats/Recorder.hpp"
#include "storage/DataNotFound.hpp"
#include "storage/Identifier.hpp"
#include "types/Check.hpp"
#include "types/SharedSettings.hpp"

using msg::IMessage;
using msg::Timer;
using msg::value_of;
using peer::Fetch;
using peer::PeerSearch;
using peer::Seeker;
using stats::Recorder;
using std::exception;
using std::find;
using std::nullopt;
using std::optional;
using std::scoped_lock;
using storage::DataNotFound;
using storage::Identifier;
using types::Check;
using types::search_workers_setting;

// The thread takes these events, which api::DataHandler, api::SearchHandler,
// and msg::Timer post from other files, so nothing here would make their
// messages' virtual to_string(), which value_of() casts to.
template class msg::Message<DataNotFound>;
template class msg::Message<Recorder::SearchRequested>;
template class msg::Message<Timer::Tick>;

namespace {

using SearchRequested = Recorder::SearchRequested;

} // namespace

namespace peer {

Seeker::Seeker(Fetch& fetch, Peers peers, const Settings& settings,
               const ClockFunction& clock)
    : m_fetch(&fetch)
    , m_peers(Check::present(std::move(peers), "A seeker's peers"))
    , m_workers(Check::positive(settings.workers, search_workers_setting))
    , m_clock(clock)
    , m_search(settings.search, clock)
    , m_channel({DataNotFound::name, SearchRequested::name, pass_due},
                [this](const IMessage::Ptr& message) { _handle(message); })
    , m_timer(pass_due, Check::positive(settings.check_interval_ms,
                                        "The interval passes are looked for at")) {}

Seeker::~Seeker() {
    {
        const scoped_lock lock(m_mutex);

        m_stopping = true;
        m_waiting_to_fetch.clear();
    }

    m_timer.stop();
    m_channel.stop();
    m_fetch->stop();
    m_jobs.stop();
}

void Seeker::_handle(const IMessage::Ptr& message) {
    if (const auto* const lacked = value_of<DataNotFound>(message)) {
        _queue_fetch(lacked->identifier);
    } else if (const auto* const requested = value_of<SearchRequested>(message)) {
        _search(*requested);
    } else if (nullptr != value_of<Timer::Tick>(message)) {
        _start_passes_if_due();
        _resume_fetches();
    } else {
        lWarn << "Not an event the seeker takes:" << message->to_string();
    }
}

// Fetches identifier's content, on a thread of its own, unless as many
// fetches are under way as may be, when it waits its turn, unless it waits
// already. A fetch waiting for its next pass is not counted.
void Seeker::_queue_fetch(const Identifier& identifier) {
    const scoped_lock lock(m_mutex);

    if (m_stopping) {
        return;
    }

    if (m_active_fetches >= m_workers) {
        if (m_waiting_to_fetch.end()
            == find(m_waiting_to_fetch.begin(), m_waiting_to_fetch.end(), identifier)) {
            m_waiting_to_fetch.push_back(identifier);
        }

        return;
    }

    ++m_active_fetches;
    m_jobs.start([this, to_fetch = identifier] { _fetch_from(to_fetch); });
}

// Carries on each fetch whose next pass has come due, as _queue_fetch() does.
void Seeker::_resume_fetches() {
    for (const auto& identifier : m_fetch->take_due()) {
        _queue_fetch(identifier);
    }
}

// Starts a search of the peers for what requested names, and makes its first
// pass at once, unless passes are being made, when it is made once they are.
void Seeker::_search(const SearchRequested& requested) {
    optional<PeerSearch::Asker> asker;

    if (requested.node) {
        asker = PeerSearch::Asker{*requested.node, requested.relays};
    }

    if (!m_search.start(requested.prefix, asker)) {
        return;
    }

    const scoped_lock lock(m_mutex);

    if (m_making_passes) {
        m_pass_again = true;
        return;
    }

    _start_passes();
}

// Makes the passes due now, unless they are being made, or none is due.
void Seeker::_start_passes_if_due() {
    const scoped_lock lock(m_mutex);

    if (m_making_passes || !m_next_pass_due || m_clock() < *m_next_pass_due) {
        return;
    }

    _start_passes();
}

// Makes the passes due now, on a thread of its own. Called holding m_mutex.
void Seeker::_start_passes() {
    if (m_stopping) {
        return;
    }

    m_making_passes = true;
    m_next_pass_due.reset();
    m_jobs.start([this] { _make_passes(); });
}

// Fetches identifier's content, then each that waits its turn, until none
// waits or it is stopping.
void Seeker::_fetch_from(Identifier identifier) {
    optional<Identifier> next = std::move(identifier);

    while (next) {
        try {
            (void)m_fetch->fetch(*next);
        } catch (const exception& error) {
            lErr << "Could not fetch" << next->to_string() + ":" << error.what();
        }

        const scoped_lock lock(m_mutex);

        if (m_stopping || m_waiting_to_fetch.empty()) {
            --m_active_fetches;
            next = nullopt;
        } else {
            next = m_waiting_to_fetch.front();
            m_waiting_to_fetch.pop_front();
        }
    }
}

// Makes each pass due now, and notes when the next is due: at once, for a
// search that began while they were made, as they may have passed it over.
void Seeker::_make_passes() {
    optional<Clock::time_point> next;

    try {
        next = m_search.make_passes(m_peers());
    } catch (const exception& error) {
        lErr << "Could not search the peers:" << error.what();
    }

    const scoped_lock lock(m_mutex);

    m_making_passes = false;
    m_next_pass_due = m_pass_again ? m_clock() : next;
    m_pass_again = false;
}

} // namespace peer
