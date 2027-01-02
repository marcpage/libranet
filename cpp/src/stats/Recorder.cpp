#include "Recorder.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "ContentUses.hpp"
#include "NodeAddresses.hpp"
#include "Sought.hpp"
#include "db/Database.hpp"
#include "eviction/Evictor.hpp"
#include "eviction/Scorer.hpp"
#include "logger/Logger.hpp"
#include "msg/Channel.hpp"
#include "msg/IMessage.hpp"
#include "msg/Message.hpp"
#include "msg/Timer.hpp"
#include "protocol/NodeList.hpp"
#include "protocol/SeekList.hpp"
#include "storage/DataDeleted.hpp"
#include "storage/DataNotFound.hpp"
#include "storage/DataRequested.hpp"
#include "storage/DataShunned.hpp"
#include "storage/DataStored.hpp"
#include "storage/HashPrefix.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"
#include "types/Check.hpp"
#include "types/SharedSettings.hpp"

using db::Database;
using eviction::Evictor;
using eviction::Scorer;
using msg::Channel;
using msg::IMessage;
using msg::Message;
using msg::Timer;
using msg::value_of;
using protocol::NodeList;
using stats::ContentUses;
using stats::NodeAddresses;
using stats::Recorder;
using stats::Sought;
using std::back_inserter;
using std::copy_if;
using std::inserter;
using std::map;
using std::max;
using std::pair;
using std::set;
using std::size_t;
using std::stable_sort;
using std::string;
using std::tie;
using std::to_string;
using std::transform;
using std::uintmax_t;
using std::vector;
using std::filesystem::path;
using storage::DataDeleted;
using storage::DataNotFound;
using storage::DataRequested;
using storage::DataShunned;
using storage::DataStored;
using storage::HashPrefix;
using storage::IDataSource;
using storage::Identifier;
using types::Check;
using types::derive_interval_setting;
using types::max_candidates_setting;

// The thread takes these events, which others post from other files, so
// nothing here would make their messages' virtual to_string(), which
// value_of() casts to.
template class msg::Message<DataDeleted>;
template class msg::Message<DataNotFound>;
template class msg::Message<DataRequested>;
template class msg::Message<DataShunned>;
template class msg::Message<DataStored>;
template class msg::Message<Evictor::CandidatesRequested>;
template class msg::Message<Recorder::ConnectionFailed>;
template class msg::Message<Recorder::ConnectionOpened>;
template class msg::Message<Recorder::NodesReceived>;
template class msg::Message<Recorder::SearchRequested>;

namespace {

using Candidate = NodeAddresses::Candidate;
using CandidatesRequested = Evictor::CandidatesRequested;
using Clock = Recorder::Clock;
using Held = ContentUses::Held;
using Milliseconds = Recorder::Milliseconds;
using Source = NodeAddresses::Source;
using Uses = ContentUses::Uses;

// An object held, and how soon it goes.
struct Scored {
    double score = 0.0;
    Held held;
};

// The entries received names, in a list for each way they were learned.
map<Source, NodeList> lists_by_source(const Recorder::NodesReceived& received) {
    map<Source, NodeList> lists;

    for (const auto& entry : received.nodes.entries()) {
        const auto found = received.sources.find(entry.endpoint);
        const auto source = received.sources.end() == found ? Source::Relayed : found->second;

        lists[source].add(entry.endpoint, entry.node_id);
    }

    return lists;
}

// Records each address received names, as learned in the way it says.
void record_received(NodeAddresses& addresses, const Recorder::NodesReceived& received) {
    for (const auto& [source, list] : lists_by_source(received)) {
        addresses.record_learned(list, source);
    }

    lInfo << "A node list named" << received.nodes.entries().size() << "addresses";
}

// The tables the database holds, made as it opens if they are missing.
string schema() {
    return string(NodeAddresses::schema) + ";\n" + string(ContentUses::schema) + ";\n"
           + string(Sought::schema);
}

// own_endpoints, once they are known to be endpoints. Throws
// invalid_argument for one that is not, as NodeList does.
vector<string> checked_endpoints(const Identifier& own_id, vector<string> own_endpoints) {
    (void)NodeList(own_id, own_endpoints);
    return own_endpoints;
}

// The size of each object held, by identifier.
map<string, size_t> sizes_by_name(const vector<Held>& held) {
    map<string, size_t> sizes;

    transform(held.begin(), held.end(), inserter(sizes, sizes.end()), [](const Held& object) {
        return pair(object.identifier.to_string(), object.uses.size.value_or(0));
    });
    return sizes;
}

// The extremes of held, at now, that each of it is scored against, with
// node the node id's hash.
Scorer::Extremes extremes_of(const vector<Held>& held, const HashPrefix& node,
                             Clock::time_point now) {
    Scorer::Extremes extremes;

    for (const auto& object : held) {
        const auto used = object.uses.last_used();

        if (used) {
            extremes.longest_unused = max(extremes.longest_unused, now - *used);
        }

        extremes.most_requests = max(extremes.most_requests, object.uses.requests);
        extremes.most_matching_bits =
            max(extremes.most_matching_bits, node.matching_bits(object.identifier));
    }

    return extremes;
}

// Whether left goes before right: it scores higher, or as high with a hash,
// then an algorithm, that sorts first.
bool goes_before(const Scored& left, const Scored& right) {
    if (left.score != right.score) {
        return left.score > right.score;
    }

    const auto& one = left.held.identifier;
    const auto& other = right.held.identifier;

    return tie(one.hash(), one.algorithm()) < tie(other.hash(), other.algorithm());
}

// held, but for the object identifier names.
vector<Held> but_for(const vector<Held>& held, const Identifier& identifier) {
    vector<Held> others;

    copy_if(held.begin(), held.end(), back_inserter(others),
            [&identifier](const Held& object) { return object.identifier != identifier; });
    return others;
}

// What held holds, but for own_id's key, in the order to let it go, at now.
vector<Scored> ranked(const vector<Held>& held, const Identifier& own_id, Clock::time_point now,
                      const Scorer::Floors& floors) {
    const auto others = but_for(held, own_id);
    const Scorer scoring(own_id, now, extremes_of(others, HashPrefix::parse(own_id.hash()), now),
                         floors);
    vector<Scored> scored;

    transform(others.begin(), others.end(), back_inserter(scored), [&scoring](const Held& object) {
        const auto& uses = object.uses;
        const auto score = scoring.score(object.identifier, uses.size.value_or(0), uses.requests,
                                         uses.last_used());

        return Scored{score, object};
    });
    stable_sort(scored.begin(), scored.end(), goes_before);
    return scored;
}

// The objects held to let go of first, at now, but for own_id's key and
// those asked names: enough to free the bytes asked for, or most.
Evictor::Candidates candidates_for(const ContentUses& content_uses, const Identifier& own_id,
                                   Clock::time_point now, const CandidatesRequested& asked,
                                   size_t most, const Scorer::Floors& floors) {
    set<string> excluded;
    Evictor::Candidates candidates;
    uintmax_t covered = 0;

    transform(asked.exclude.begin(), asked.exclude.end(), inserter(excluded, excluded.end()),
              [](const Identifier& identifier) { return identifier.to_string(); });

    for (const auto& [score, object] : ranked(content_uses.held(), own_id, now, floors)) {
        if (candidates.objects.size() >= most) {
            break;
        }

        if (0 != excluded.count(object.identifier.to_string())) {
            continue;
        }

        candidates.objects.push_back({object.identifier, object.uses.size.value_or(0)});
        covered += candidates.objects.back().size;

        if (covered >= asked.bytes) {
            break;
        }
    }

    return candidates;
}

// Records in content_uses what store holds that it lacks, or give another
// size, as stored now, and what they say is held that it does not hold as
// deleted. What is stored or deleted while it is read is posted too, and so is
// put right by the events that wait behind this.
void compare(const IDataSource& store, ContentUses& content_uses) {
    auto unseen = sizes_by_name(content_uses.held());
    size_t added = 0;

    for (const auto& object : store.held()) {
        const auto size = static_cast<size_t>(object.size);
        const auto recorded = unseen.find(object.identifier.to_string());

        if (unseen.end() == recorded || recorded->second != size) {
            content_uses.record_stored(object.identifier, size);
            ++added;
        }

        if (unseen.end() != recorded) {
            unseen.erase(recorded);
        }
    }

    for (const auto& [name, size] : unseen) {
        content_uses.record_deleted(Identifier::parse(name));
    }

    if (added > 0 || !unseen.empty()) {
        lInfo << "The records lacked" << added << "objects the store holds, and named"
              << unseen.size() << "it does not";
    }
}

// Whether content_uses says that identifier is shunned.
bool is_shunned(const ContentUses& content_uses, const Identifier& identifier) {
    return content_uses.uses(identifier).value_or(Uses()).shunned_at.has_value();
}

} // namespace

namespace stats {

Recorder::NodesReceived::operator string() const {
    return to_string(nodes.entries().size()) + " addresses, " + to_string(sources.size())
           + " not relayed";
}

Recorder::ConnectionOpened::operator string() const {
    return node_id.to_string() + " reached at " + endpoint;
}

Recorder::ConnectionFailed::operator string() const {
    return node_id.to_string() + " not reached at " + endpoint;
}

Recorder::NodesUpdated::operator string() const {
    return to_string(nodes.entries().size()) + " entries, " + to_string(added.entries().size())
           + " new";
}

Recorder::CandidatesUpdated::operator string() const {
    return to_string(candidates.size()) + " candidates";
}

Recorder::SearchRequested::operator string() const {
    if (!node) {
        return prefix.to_string();
    }

    return prefix.to_string() + " from " + node->to_string() + ", to be passed on "
           + to_string(relays) + " more times";
}

Recorder::SeekUpdated::operator string() const {
    return to_string(seek_list.data().size()) + " identifiers, "
           + to_string(seek_list.search().size()) + " prefixes";
}

Recorder::Recorder(IDataSource::Ptr store, const path& database_path, Identifier own_id,
                   vector<string> own_endpoints, Settings settings, ClockFunction clock)
    : m_store(Check::present(std::move(store), "A recorder's store"))
    , m_own_id(std::move(own_id))
    , m_own_endpoints(checked_endpoints(m_own_id, std::move(own_endpoints)))
    , m_derive_interval_ms(Check::positive(settings.derive_interval_ms,
                                           derive_interval_setting))
    , m_max_candidates(Check::positive(settings.max_candidates, max_candidates_setting))
    , m_eviction_floors(settings.eviction_floors)
    , m_clock(clock)
    , m_database(Database::open_or_replace(database_path, schema()))
    , m_addresses(m_database, settings.limits, clock)
    , m_content_uses(m_database, clock)
    , m_sought(m_database, settings.seek_entry_ttl_ms, std::move(clock))
    , m_batch(m_database)
    , m_node_list(m_own_id, m_own_endpoints)
    , m_channel({
                    CandidatesRequested::name,
                    ConnectionFailed::name,
                    ConnectionOpened::name,
                    DataDeleted::name,
                    DataNotFound::name,
                    DataRequested::name,
                    DataShunned::name,
                    DataStored::name,
                    NodesReceived::name,
                    SearchRequested::name,
                    derive_due,
                },
                [this](const IMessage::Ptr& message) { _receive(message); })
    , m_timer(derive_due, m_derive_interval_ms) {
    Channel::post(derive_due, Timer::Tick{derive_due, 0});
}

vector<Identifier> Recorder::shunned_in(const path& database_path) {
    auto database = Database::open_or_replace(database_path, schema());

    return ContentUses(database).shunned();
}

void Recorder::_receive(const IMessage::Ptr& message) {
    if (const auto* const shunned = value_of<DataShunned>(message)) {
        m_shunned.push_back(shunned->identifier);
        _commit_shunned();
        return;
    }

    const auto is_tick = nullptr != value_of<Timer::Tick>(message);

    if (is_tick) {
        m_batch.commit();
    }

    m_batch.record([this, &message] { _handle(message); });

    if (is_tick && !m_shunned.empty()) {
        _commit_shunned();
    }

    // After the lists are posted, as reading a large store takes a while. One
    // that fails, or whose own changes are lost, is tried again at the next
    // tick.
    if (is_tick && m_compared_losses != m_batch.losses()) {
        m_batch.record([this] { compare(*m_store, m_content_uses); });
        m_compared_losses = m_batch.losses();
    }
}

// Those that cannot be committed, as on a full disk, wait for the next tick.
void Recorder::_commit_shunned() {
    const auto losses = m_batch.losses();

    m_batch.record([this] {
        auto was_sought = false;

        for (const auto& identifier : m_shunned) {
            m_content_uses.record_shunned(identifier);
            was_sought = m_sought.record_found(identifier) || was_sought;
        }

        if (was_sought) {
            _post_seek_list();
        }
    });
    m_batch.commit();

    if (m_batch.losses() == losses) {
        m_shunned.clear();
    }
}

void Recorder::_handle(const IMessage::Ptr& message) {
    if (const auto* const received = value_of<NodesReceived>(message)) {
        record_received(m_addresses, *received);
    } else if (const auto* const opened = value_of<ConnectionOpened>(message)) {
        m_addresses.record_success(opened->node_id, opened->endpoint);
    } else if (const auto* const failed = value_of<ConnectionFailed>(message)) {
        m_addresses.record_failure(failed->node_id, failed->endpoint);
    } else if (const auto* const requested = value_of<DataRequested>(message)) {
        m_content_uses.record_requested(requested->identifier);
    } else if (const auto* const lacked = value_of<DataNotFound>(message)) {
        if (!is_shunned(m_content_uses, lacked->identifier)
            && m_sought.record_sought(lacked->identifier)) {
            _post_seek_list();
        }
    } else if (const auto* const search = value_of<SearchRequested>(message)) {
        if (m_sought.record_sought(search->prefix)) {
            _post_seek_list();
        }
    } else if (const auto* const stored = value_of<DataStored>(message)) {
        if (m_sought.record_found(stored->identifier)) {
            _post_seek_list();
        }

        m_content_uses.record_stored(stored->identifier, stored->size);
    } else if (const auto* const deleted = value_of<DataDeleted>(message)) {
        m_content_uses.record_deleted(deleted->identifier);
    } else if (const auto* const asked = value_of<CandidatesRequested>(message)) {
        Channel::post(candidates_for(m_content_uses, m_own_id, m_clock(), *asked,
                                     m_max_candidates, m_eviction_floors));
    } else if (nullptr != value_of<Timer::Tick>(message)) {
        _derive();
    } else {
        lWarn << "Not an event stats records:" << message->to_string();
    }
}

void Recorder::_derive() {
    auto nodes = m_addresses.node_list(m_own_id, m_own_endpoints);
    auto candidates = m_addresses.candidates(m_own_id);

    if (!m_derived || m_node_list != nodes) {
        Channel::post(NodesUpdated{nodes, nodes.without(m_node_list)});
        m_node_list = std::move(nodes);
    }

    if (!m_derived || m_candidates != candidates) {
        Channel::post(CandidatesUpdated{candidates});
        m_candidates = std::move(candidates);
    }

    m_sought.forget_expired();
    _post_seek_list();
    m_derived = true;
}

void Recorder::_post_seek_list() {
    auto seek = m_sought.seek_list();

    if (!m_derived || m_seek_list != seek) {
        Channel::post(SeekUpdated{seek});
        m_seek_list = std::move(seek);
    }
}

} // namespace stats
