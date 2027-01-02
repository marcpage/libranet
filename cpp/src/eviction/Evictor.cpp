#include "Evictor.hpp"

#include <algorithm>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "logger/Logger.hpp"
#include "msg/Channel.hpp"
#include "msg/IMessage.hpp"
#include "msg/Message.hpp"
#include "msg/Timer.hpp"
#include "storage/DataAlreadyHeld.hpp"
#include "storage/DataDeleted.hpp"
#include "storage/DataNotStored.hpp"
#include "storage/DataShunned.hpp"
#include "storage/DataStored.hpp"
#include "storage/Departures.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"
#include "storage/StorageFull.hpp"
#include "types/Check.hpp"
#include "types/Constants.hpp"
#include "types/SharedSettings.hpp"

using eviction::Evictor;
using logger::Logger;
using msg::Channel;
using msg::IMessage;
using msg::Timer;
using msg::value_of;
using std::back_inserter;
using std::copy_if;
using std::exception;
using std::find;
using std::function;
using std::make_unique;
using std::map;
using std::max;
using std::min;
using std::nullopt;
using std::optional;
using std::remove_if;
using std::string;
using std::to_string;
using std::uintmax_t;
using std::vector;
using std::filesystem::path;
using std::filesystem::space;
using storage::DataAlreadyHeld;
using storage::DataDeleted;
using storage::DataNotStored;
using storage::DataShunned;
using storage::DataStored;
using storage::Departures;
using storage::IDataSource;
using storage::Identifier;
using storage::StorageFull;
using types::candidates_timeout_setting;
using types::Check;
using types::max_block_size;
using types::max_hand_offs_setting;
using types::storage_check_interval_setting;
using types::stored_grace_setting;

// The thread takes these events, which others post from other files, so
// nothing here would make their messages' virtual to_string(), which
// value_of() casts to.
template class msg::Message<DataAlreadyHeld>;
template class msg::Message<DataNotStored>;
template class msg::Message<DataShunned>;
template class msg::Message<DataStored>;
template class msg::Message<Evictor::Candidates>;
template class msg::Message<Timer::Tick>;

namespace {

using Clock = Evictor::Clock;
using FreeSpace = Evictor::FreeSpace;
using HandOff = function<optional<Identifier>(const Identifier&)>;
using Held = Evictor::Held;
using Milliseconds = Evictor::Milliseconds;
using Peers = Evictor::Peers;
using Settings = Evictor::Settings;

// peers, once each of its functions is known to be one. Throws
// invalid_argument when one is not.
Peers checked_peers(Peers peers) {
    peers.hand_off = Check::present(std::move(peers.hand_off), "An evictor's hand-off");
    peers.connected = Check::present(std::move(peers.connected), "An evictor's connected nodes");
    return peers;
}

// settings, once each is known to be one it can use. Throws
// invalid_argument, naming the setting, when one is not.
Settings checked_settings(const Settings& settings) {
    (void)Check::positive(settings.max_hand_offs, max_hand_offs_setting);
    (void)Check::at_least(settings.stored_grace_ms, Milliseconds::zero(),
                          stored_grace_setting);
    (void)Check::positive(settings.candidates_timeout_ms, candidates_timeout_setting);
    (void)Check::positive(settings.check_interval_ms, storage_check_interval_setting);
    return settings;
}

// How far short of each limit settings have eviction aim: as many objects as
// large as one may be (HighLevelDesign §4.3) as may be handed off at once.
uintmax_t headroom_bytes_of(const Settings& settings) {
    return static_cast<uintmax_t>(settings.max_hand_offs) * max_block_size;
}

// How far amount is beyond limit; 0 when it is within it.
uintmax_t beyond(uintmax_t amount, uintmax_t limit) {
    return amount > limit ? amount - limit : 0;
}

// The bytes the objects being handed off take.
uintmax_t total_bytes_of(const map<string, Held>& handing_off) {
    uintmax_t bytes = 0;

    for (const auto& [name, held] : handing_off) {
        bytes += held.size;
    }

    return bytes;
}

// Whether identifiers names identifier.
bool contains(const vector<Identifier>& identifiers, const Identifier& identifier) {
    return identifiers.end() != find(identifiers.begin(), identifiers.end(), identifier);
}

// Forgets what stored names that was stored at since or before, as its
// grace is over.
void forget_before(map<string, Clock::time_point>& stored, Clock::time_point since) {
    for (auto entry = stored.begin(); entry != stored.end();) {
        if (entry->second <= since) {
            entry = stored.erase(entry);
        } else {
            ++entry;
        }
    }
}

// The node id of the peer hand_off says took identifier, if one did. A
// hand-off that throws took it to none, and is logged, as the thread it
// runs on has no one else to tell.
optional<Identifier> taker_of(const HandOff& hand_off, const Identifier& identifier) {
    try {
        return hand_off(identifier);
    } catch (const exception& error) {
        lWarn << "Could not hand off" << identifier.to_string() + ":" << error.what();
    }

    return nullopt;
}

// Whether identifier is to be kept for now: it is one of kept, is being
// handed off, as handing_off names, or was stored within its grace, as stored
// names.
bool passes_over(const map<string, Held>& handing_off,
                 const map<string, Clock::time_point>& stored, const Identifier& identifier,
                 const vector<Identifier>& kept) {
    const auto name = identifier.to_string();

    return contains(kept, identifier) || 0 != handing_off.count(name) || 0 != stored.count(name);
}

// The keys signatures are checked against now: those of the nodes connected
// either way, as peers says, and this node's own, own_id.
vector<Identifier> kept_keys(const Peers& peers, const Identifier& own_id) {
    auto kept = peers.connected();

    kept.push_back(own_id);
    return kept;
}

// The bytes to let go of for storage to be headroom within each of the limits
// settings sets, with free_space() bytes free and held bytes held; 0 when it
// is.
uintmax_t excess_bytes_of(const Settings& settings, const FreeSpace& free_space, uintmax_t held,
                          uintmax_t headroom) {
    uintmax_t excess = 0;

    if (settings.min_free_bytes > 0) {
        excess = beyond(settings.min_free_bytes + headroom, free_space());
    }

    if (settings.max_storage_bytes) {
        excess = max(excess, beyond(held + headroom, *settings.max_storage_bytes));
    }

    return excess;
}

// Whether one more object, as large as one may be, would pass one of the
// limits settings sets, with free_space() bytes free and held bytes held.
bool is_full(const Settings& settings, const FreeSpace& free_space, uintmax_t held) {
    return excess_bytes_of(settings, free_space, held, max_block_size) > 0;
}

// Posts whether storage is full, which it gives back.
bool posted_full(bool full) {
    const StorageFull storage_full{full};

    Channel::post(storage_full);
    lDebug << "Storage is" << string(storage_full);
    return full;
}

} // namespace

namespace eviction {

Evictor::CandidatesRequested::operator string() const {
    return to_string(bytes) + " bytes, " + to_string(exclude.size()) + " left out";
}

Evictor::Candidates::operator string() const {
    return to_string(objects.size()) + " objects";
}

Evictor::HandedOff::operator string() const {
    return held.identifier.to_string() + " taken by "
           + (holder ? holder->to_string() : string("no peer"));
}

Evictor::FreeSpace Evictor::free_space_in(path directory) {
    // Named in full: with space() brought in by a using-declaration,
    // cppcheck takes the variable Json's serializer names space for it, and
    // reports that variable unread.
    return [directory = std::move(directory)] {
        return space(directory).available;
    };
}

Evictor::Evictor(Identifier own_id, IDataSource::Ptr store, Departures::Ptr departures,
                 Peers peers, FreeSpace free_space, Settings settings, ClockFunction clock)
    : m_own_id(std::move(own_id))
    , m_store(Check::present(std::move(store), "An evictor's store"))
    , m_departures(Check::present(std::move(departures), "An evictor's departures"))
    , m_peers(checked_peers(std::move(peers)))
    , m_free_space(Check::present(std::move(free_space), "An evictor's reading of the bytes free"))
    , m_settings(checked_settings(settings))
    , m_clock(Check::present(std::move(clock), "An evictor's clock"))
    , m_held_bytes(m_settings.max_storage_bytes ? m_store->size() : 0)
    , m_full(posted_full(is_full(m_settings, m_free_space, m_held_bytes)))
    , m_channel({
                    Candidates::name,
                    DataAlreadyHeld::name,
                    DataNotStored::name,
                    DataShunned::name,
                    DataStored::name,
                    HandedOff::name,
                    check_due,
                },
                [this](const IMessage::Ptr& message) { _handle(message); })
    , m_timer(check_due, m_settings.check_interval_ms) {}

Evictor::~Evictor() {
    m_timer.stop();
    m_channel.stop();
    m_jobs.stop();
}

// Handles message, once what was stored before the grace is forgotten, and
// posts whether storage is full if that changed.
void Evictor::_handle(const IMessage::Ptr& message) {
    forget_before(m_stored_at, m_clock() - m_settings.stored_grace_ms);

    if (const auto* const stored = value_of<DataStored>(message)) {
        _handle_stored(*stored);
    } else if (const auto* const already_held = value_of<DataAlreadyHeld>(message)) {
        // Whoever sent it may have deleted its own copy.
        m_stored_at[already_held->identifier.to_string()] = m_clock();
    } else if (const auto* const shunned = value_of<DataShunned>(message)) {
        _handle_shunned(shunned->identifier);
    } else if (nullptr != value_of<DataNotStored>(message)
               || nullptr != value_of<Timer::Tick>(message)) {
        _check();
    } else if (const auto* const candidates = value_of<Candidates>(message)) {
        _take_candidates(*candidates);
    } else if (const auto* const handed_off = value_of<HandedOff>(message)) {
        _handle_handed_off(*handed_off);
    } else {
        lWarn << "Not an event eviction takes:" << message->to_string();
    }

    _note_full();
}

// Keeps stored for its grace, counts it, and checks storage.
void Evictor::_handle_stored(const DataStored& stored) {
    m_stored_at[stored.identifier.to_string()] = m_clock();

    if (m_settings.max_storage_bytes) {
        m_held_bytes += stored.size;
    }

    _check();
}

// Deletes identifier, if it is held, offering it to no peer, unless it is a
// key to be kept.
void Evictor::_handle_shunned(const Identifier& identifier) {
    const auto name = identifier.to_string();

    if (contains(kept_keys(m_peers, m_own_id), identifier)) {
        lInfo << name << "is shunned, but signatures are checked against it, so it is kept";
        return;
    }

    const auto body = m_store->get(identifier);

    if (!m_store->remove(identifier)) {
        return;
    }

    lInfo << "Deleted" << name + ", which is shunned";

    // What may still name it would have it counted as deleted again.
    m_handing_off.erase(name);
    m_departing.erase(name);
    m_candidates.erase(remove_if(m_candidates.begin(), m_candidates.end(),
                                 [&identifier](const Held& held) {
        return held.identifier == identifier;
    }),
                       m_candidates.end());

    if (m_candidates_asked_at) {
        m_shunned.insert(name);
    }

    _forget({identifier, body ? body->size() : 0});
    _evict();
}

// Checks storage, with new hand-offs, and a new list, allowed again.
void Evictor::_check() {
    m_hand_offs_held_off = false;
    m_may_ask_candidates = true;
    _evict();
}

// Works through candidates, the list asked for, but for what was shunned since
// it was. One that is empty leaves nothing to let go of until the next check.
void Evictor::_take_candidates(const Candidates& candidates) {
    m_candidates_asked_at.reset();
    m_candidates.clear();
    copy_if(candidates.objects.begin(), candidates.objects.end(), back_inserter(m_candidates),
            [this](const Held& held) {
        return 0 == m_shunned.count(held.identifier.to_string());
    });
    m_shunned.clear();

    if (!candidates.objects.empty()) {
        _evict();
        return;
    }

    const auto over = excess_bytes_of(m_settings, m_free_space, m_held_bytes, 0);

    if (over > 0 && m_handing_off.empty()) {
        lAt(m_warned_over_limits ? Logger::Level::Debug : Logger::Level::Warning)
            << "Storage is" << over << "bytes over its limits, with nothing left to let go of";
        m_warned_over_limits = true;
    } else {
        lDebug << "Nothing more to let go of for now";
    }
}

// Deletes what a peer took, unless it is to be kept now, and carries on.
// What no peer took holds off new hand-offs until the next check. What was
// shunned meanwhile is deleted already.
void Evictor::_handle_handed_off(const HandedOff& handed_off) {
    const auto& held = handed_off.held;
    const auto name = held.identifier.to_string();
    // Lasts until held is deleted, or kept.
    const auto departure = m_departing.extract(name);

    if (0 == m_handing_off.erase(name) && !m_store->has(held.identifier)) {
        lDebug << name << "was deleted while it was handed off";
        return;
    }

    if (!handed_off.holder) {
        lInfo << "No peer took" << held.identifier.to_string() + ", so it is kept for now";
        m_hand_offs_held_off = true;
        return;
    }

    if (passes_over(m_handing_off, m_stored_at, held.identifier, kept_keys(m_peers, m_own_id))) {
        lInfo << held.identifier.to_string() << "is to be kept now, so it is not deleted";
    } else {
        _delete(held, *handed_off.holder);
    }

    _evict();
}

// Says, once, that storage is within its limits again after a warning that it
// was over them.
void Evictor::_note_back_within_limits() {
    if (m_warned_over_limits
        && 0 == excess_bytes_of(m_settings, m_free_space, m_held_bytes, 0)) {
        m_warned_over_limits = false;
        lInfo << "Storage is back within its limits";
    }
}

// Posts whether storage is full, if it is not as last posted.
void Evictor::_note_full() {
    const auto full = is_full(m_settings, m_free_space, m_held_bytes);

    if (full != m_full) {
        m_full = posted_full(full);
    }
}

// Starts hand-offs from the list, asking for one when it runs out, until
// those under way would bring storage the headroom within its limits once
// they are deleted, or as many are under way as may be.
void Evictor::_evict() {
    _note_back_within_limits();

    const auto excess =
        excess_bytes_of(m_settings, m_free_space, m_held_bytes, headroom_bytes_of(m_settings));

    if (0 == excess) {
        m_candidates.clear();
        return;
    }

    if (m_hand_offs_held_off) {
        return;
    }

    const auto kept = kept_keys(m_peers, m_own_id);
    auto freeing = total_bytes_of(m_handing_off);

    while (freeing < excess && m_handing_off.size() < m_settings.max_hand_offs) {
        if (m_candidates.empty()) {
            _ask_candidates(excess - freeing, kept);
            return;
        }

        const auto held = m_candidates.front();

        m_candidates.pop_front();

        if (passes_over(m_handing_off, m_stored_at, held.identifier, kept)) {
            continue;
        }

        if (!m_store->has(held.identifier)) {
            lInfo << held.identifier.to_string() << "is no longer held";
            _forget(held);
            continue;
        }

        _hand_off(held);
        freeing += held.size;
    }
}

// Asks for the objects to let go of first, enough to free bytes, leaving
// out kept and what is being handed off or is within its grace: unless no
// list may be asked for since the last, or the last asked for is not yet
// overdue.
void Evictor::_ask_candidates(uintmax_t bytes, const Identifiers& kept) {
    const auto now = m_clock();

    if (!m_may_ask_candidates
        || (m_candidates_asked_at
            && now - *m_candidates_asked_at < m_settings.candidates_timeout_ms)) {
        return;
    }

    CandidatesRequested request{bytes, kept};

    for (const auto& [name, held] : m_handing_off) {
        request.exclude.push_back(held.identifier);
    }

    for (const auto& [name, stored_at] : m_stored_at) {
        request.exclude.push_back(Identifier::parse(name));
    }

    m_may_ask_candidates = false;
    m_candidates_asked_at = now;
    Channel::post(std::move(request));
    lDebug << "Asked for content to free" << bytes << "bytes";
}

// Offers held to the peers on a thread of its own, which posts what came of
// it to this one.
void Evictor::_hand_off(const Held& held) {
    const auto name = held.identifier.to_string();
    // From before the offer, so that no peer is told that held is held.
    auto departure = make_unique<Departures::Departure>(m_departures, held.identifier);

    // Captured as copies of their own, so that moving the job moves them.
    m_jobs.start([hand_off = m_peers.hand_off, to_offer = held] {
        Channel::post(HandedOff{to_offer, taker_of(hand_off, to_offer.identifier)});
    });
    m_handing_off.emplace(name, held);
    m_departing.emplace(name, std::move(departure));
    lDebug << "Handing off" << name;
}

// Deletes held, which holder took.
void Evictor::_delete(const Held& held, const Identifier& holder) {
    if (m_store->remove(held.identifier)) {
        lInfo << "Deleted" << held.identifier.to_string() + ", which" << holder.to_string()
              << "took";
    } else {
        lInfo << held.identifier.to_string() << "was gone already when" << holder.to_string()
              << "took it";
    }

    _forget(held);
}

// Counts held as no longer held, and posts it, so that it is not listed
// again; and allows a new list, as there is less to let go of.
void Evictor::_forget(const Held& held) {
    m_held_bytes -= min(m_held_bytes, static_cast<uintmax_t>(held.size));
    m_may_ask_candidates = true;
    Channel::post(DataDeleted{held.identifier, held.size});
}

} // namespace eviction
