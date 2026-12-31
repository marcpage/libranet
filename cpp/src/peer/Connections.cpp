#include "Connections.hpp"

#include <algorithm>
#include <exception>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "DialPlan.hpp"
#include "FirstContact.hpp"
#include "NodeListPublisher.hpp"
#include "PeerConnection.hpp"
#include "PeerSession.hpp"
#include "SeekFulfiller.hpp"
#include "http/Url.hpp"
#include "identity/MessageVerifier.hpp"
#include "identity/NodeIdentity.hpp"
#include "logger/Logger.hpp"
#include "msg/Channel.hpp"
#include "msg/IMessage.hpp"
#include "msg/Message.hpp"
#include "msg/Timer.hpp"
#include "net/Address.hpp"
#include "protocol/NodeList.hpp"
#include "protocol/SeekList.hpp"
#include "stats/Recorder.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"
#include "types/Check.hpp"
#include "types/Converter.hpp"

using http::Url;
using identity::MessageVerifier;
using identity::NodeIdentity;
using msg::Channel;
using msg::IMessage;
using msg::Message;
using msg::Timer;
using msg::value_of;
using net::Address;
using peer::Connections;
using peer::PeerConnection;
using peer::PeerSession;
using peer::SeekFulfiller;
using protocol::NodeList;
using protocol::SeekList;
using stats::Recorder;
using std::any_of;
using std::exception;
using std::find_if;
using std::invalid_argument;
using std::make_shared;
using std::nullopt;
using std::optional;
using std::remove_if;
using std::runtime_error;
using std::scoped_lock;
using std::shared_ptr;
using std::string;
using std::string_view;
using std::to_string;
using std::vector;
using std::weak_ptr;
using storage::IDataSource;
using storage::Identifier;
using types::Check;
using types::Converter;

// The thread takes these events, which stats::Recorder posts from another
// file, so nothing here would make their messages' virtual to_string(),
// which value_of() casts to.
template class msg::Message<Recorder::CandidatesUpdated>;
template class msg::Message<Recorder::NodesUpdated>;
template class msg::Message<Recorder::SeekUpdated>;
// And these, which config::ConnectHandler and msg::Timer post.
template class msg::Message<Connections::DialRequested>;
template class msg::Message<Timer::Tick>;

namespace {

using CandidatesUpdated = Recorder::CandidatesUpdated;
using ConnectionFailed = Recorder::ConnectionFailed;
using ConnectionOpened = Recorder::ConnectionOpened;
using NodesUpdated = Recorder::NodesUpdated;
using SeekUpdated = Recorder::SeekUpdated;
using AddressDialed = Connections::AddressDialed;
using DialRequested = Connections::DialRequested;
using Outcome = AddressDialed::Outcome;
using Milliseconds = Connections::Milliseconds;

// The address endpoint names. Throws invalid_argument for one that is not
// an http URL naming a host, as the node dials only http (HttpApi §3.1).
Address address_of(const string& endpoint) {
    const auto url = Url::try_parse(endpoint);
    const auto port = url ? url->effective_port() : nullopt;

    if (!url || !port || Url::http_scheme != Converter::lower_case(url->scheme())
        || url->host().empty()) {
        throw invalid_argument(endpoint + " is not an http endpoint");
    }

    return {url->host(), *port};
}

// Why a dial asked for reaches no node while connections are stopping,
// even one that answered.
constexpr auto stopping_detail = "connections are stopping";

} // namespace

namespace peer {

Connections::PeersConnected::operator string() const {
    return to_string(node_ids.size()) + " peers";
}

Connections::DialRequested::operator string() const {
    return "dial " + dial_id + " of " + endpoint;
}

Connections::AddressDialed::operator string() const {
    auto text = "dial " + dial_id + " " + string(outcome_name());

    if (node_id) {
        text += " " + node_id->to_string();
    }

    return detail.empty() ? text : text + ": " + detail;
}

string_view Connections::AddressDialed::outcome_name() const {
    switch (outcome) {
        case Outcome::Connected:
            return "connected";
        case Outcome::AlreadyConnected:
            return "already_connected";
        case Outcome::ThisNode:
            return "this_node";
        case Outcome::Unreached:
            break;
    }

    return "unreached";
}

Connections::Connections(const NodeIdentity& identity, const vector<string>& own_endpoints,
                         const IDataSource::Ptr& store, MessageVerifier verifier, Settings settings,
                         ClockFunction clock)
    : m_check_interval_ms(Check::positive(settings.check_interval_ms,
                                          "The interval connections are checked at"))
    , m_own_id(identity.id())
    , m_fulfiller(make_shared<SeekFulfiller>(store, settings.fulfiller))
    , m_first_contact(identity, store, std::move(verifier), m_fulfiller,
                      settings.max_decompressed_content_bytes)
    , m_node_list_publisher(m_own_id, own_endpoints)
    , m_limits(settings.limits)
    , m_seeds(std::move(settings.seeds))
    , m_seed_rest_ms(settings.rests.retry_delay_ms)
    , m_clock(clock)
    , m_dial_plan(m_own_id, settings.sizes, settings.rests, std::move(clock))
    , m_own_list(m_own_id, own_endpoints)
    , m_channel({
                    CandidatesUpdated::name,
                    NodesUpdated::name,
                    SeekUpdated::name,
                    DialRequested::name,
                    check_due,
                },
                [this](const IMessage::Ptr& message) { _handle(message); })
    , m_timer(check_due, m_check_interval_ms) {
    const scoped_lock lock(m_mutex);

    // None yet: any named before a restart are gone.
    _post_connected();
}

Connections::~Connections() {
    // First, so that a job waiting on a connection ends.
    close();
    m_timer.stop();
    m_channel.stop();
    m_jobs.stop();
}

void Connections::close() {
    vector<weak_ptr<PeerConnection>> made;

    {
        const scoped_lock lock(m_mutex);

        m_stopping = true;
        made.swap(m_made);
    }

    for (const auto& kept : made) {
        if (const auto connection = kept.lock()) {
            connection->close();
        }
    }
}

vector<shared_ptr<PeerSession>> Connections::open_sessions() const {
    const scoped_lock lock(m_mutex);

    return _open_sessions();
}

vector<Identifier> Connections::connected_ids() const {
    const scoped_lock lock(m_mutex);
    vector<Identifier> node_ids;

    node_ids.reserve(m_peers.size());

    for (const auto& [node, peer] : m_peers) {
        node_ids.push_back(peer.session->node_id());
    }

    return node_ids;
}

bool Connections::_is_stopping() const {
    const scoped_lock lock(m_mutex);

    return m_stopping;
}

// Keeps connection for close() to close, even while first contact is made on
// it. Throws runtime_error once this is stopping.
void Connections::_keep_to_close(const shared_ptr<PeerConnection>& connection) {
    const scoped_lock lock(m_mutex);

    if (m_stopping) {
        throw runtime_error(stopping_detail);
    }

    m_made.erase(remove_if(m_made.begin(), m_made.end(),
                           [](const auto& made) { return made.expired(); }),
                 m_made.end());
    m_made.push_back(connection);
}

void Connections::_handle(const IMessage::Ptr& message) {
    if (const auto* const candidates = value_of<CandidatesUpdated>(message)) {
        {
            const scoped_lock lock(m_mutex);
            m_candidates = candidates->candidates;
        }

        _dial_planned();
    } else if (const auto* const nodes = value_of<NodesUpdated>(message)) {
        _publish_nodes(nodes->nodes, nodes->added);
    } else if (const auto* const seek = value_of<SeekUpdated>(message)) {
        const scoped_lock lock(m_mutex);
        m_own_seek_list = seek->seek_list;
    } else if (const auto* const request = value_of<DialRequested>(message)) {
        _answer_or_dial(*request);
    } else if (nullptr != value_of<Timer::Tick>(message)) {
        _check_closed();
        _dial_planned();
        _refresh_seek_lists();
    } else {
        lWarn << "Not an event connections takes:" << message->to_string();
    }
}

// Keeps nodes, to post at first contact, and posts added, the entries it
// newly names, to each node connected, on a thread of its own, so that a
// node slow to answer holds up nothing else.
void Connections::_publish_nodes(const NodeList& nodes, const NodeList& added) {
    const scoped_lock lock(m_mutex);
    NodeListPublisher::Sessions sessions;

    m_own_list = nodes;

    for (const auto& [node, peer] : m_peers) {
        sessions.push_back(peer.session);
    }

    if (m_stopping || added.entries().empty() || sessions.empty()) {
        return;
    }

    // Captured as copies of their own, so that moving the job moves them.
    m_jobs.start([this, to_post = added, sessions = std::move(sessions)] {
        (void)m_node_list_publisher.publish(to_post, sessions);
    });
}

// Lets go of each node whose connection has closed, resting it, unless this
// is stopping, and closed it.
void Connections::_check_closed() {
    const scoped_lock lock(m_mutex);
    bool changed = false;

    if (m_stopping) {
        return;
    }

    for (auto peer = m_peers.begin(); peer != m_peers.end();) {
        const auto& session = *peer->second.session;

        if (session.is_open()) {
            ++peer;
            continue;
        }

        if (session.was_turned_away()) {
            lInfo << session.node_id().to_string() << "at" << peer->second.endpoint
                  << "turned this node away";
            m_dial_plan.rest_turned_away(session.node_id());
        } else {
            lInfo << "The connection to" << session.node_id().to_string() << "at"
                  << peer->second.endpoint << "closed";
            m_dial_plan.rest_failed(session.node_id());
        }

        peer = m_peers.erase(peer);
        changed = true;
    }

    if (changed) {
        _post_connected();
    }
}

// Reads again the seek lists of the nodes connected that are due, and
// fulfills them, on a thread of its own, unless that thread is still at it.
void Connections::_refresh_seek_lists() {
    const scoped_lock lock(m_mutex);

    if (m_stopping || m_refreshing_seek_lists || m_peers.empty()) {
        return;
    }

    m_refreshing_seek_lists = true;
    m_jobs.start([this, open = _open_sessions()] {
        try {
            (void)m_fulfiller->refresh(open);
        } catch (const exception& error) {
            lErr << "Could not read the seek lists of the nodes connected:" << error.what();
        }

        const scoped_lock done(m_mutex);
        m_refreshing_seek_lists = false;
    });
}

// Dials what the plan says, once the candidates are known; or the seeds,
// while they name no node.
void Connections::_dial_planned() {
    const scoped_lock lock(m_mutex);

    if (m_stopping || !m_candidates) {
        return;
    }

    if (m_candidates->empty()) {
        _dial_seeds();
        return;
    }

    vector<Identifier> server_ids;

    server_ids.reserve(m_peers.size() + m_dialing.size());

    for (const auto& [node, peer] : m_peers) {
        server_ids.push_back(peer.session->node_id());
    }

    for (const auto& [node, node_id] : m_dialing) {
        server_ids.push_back(node_id);
    }

    for (const auto& candidate : m_dial_plan.to_dial(*m_candidates, server_ids)) {
        m_dialing.emplace(candidate.node_id.to_string(), candidate.node_id);
        m_jobs.start([this, to_dial = candidate] { _dial(to_dial); });
    }
}

// Dials each seed that is not being dialed, resting, or connected. Called
// holding m_mutex.
void Connections::_dial_seeds() {
    const auto now = m_clock();

    for (const auto& seed : m_seeds) {
        const auto resting = m_seeds_resting.find(seed.endpoint);
        const auto resting_found = m_seeds_resting.end() != resting;
        const auto seed_dialing = 0 != m_seeds_dialing.count(seed.endpoint);
        const auto connected = any_of(m_peers.begin(), m_peers.end(), [&seed](const auto& entry) {
            return entry.second.endpoint == seed.endpoint;
        });

        if (connected || seed_dialing || (resting_found && now < resting->second)) {
            continue;
        }

        m_seeds_dialing.insert(seed.endpoint);
        m_jobs.start([this, to_dial = seed] { _dial_seed(to_dial); });
    }
}

// Dials candidate at each of its endpoints in turn, until one reaches it,
// and rests it when it is not connected then.
void Connections::_dial(const Candidate& candidate) {
    for (const auto& endpoint : candidate.endpoints) {
        if (_try_endpoint(endpoint, candidate.node_id)) {
            break;
        }

        if (_is_stopping()) {
            break;
        }
    }

    {
        const scoped_lock lock(m_mutex);
        const auto node = candidate.node_id.to_string();

        m_dialing.erase(node);

        if (0 == m_peers.count(node)) {
            m_dial_plan.rest_failed(candidate.node_id);
        }
    }

    _dial_planned();
}

// Dials seed, and rests its endpoint, whatever came of it.
void Connections::_dial_seed(const Seed& seed) {
    (void)_try_endpoint(seed.endpoint, seed.node_id);

    {
        const scoped_lock lock(m_mutex);

        m_seeds_dialing.erase(seed.endpoint);
        m_seeds_resting[seed.endpoint] = m_clock() + m_seed_rest_ms;
    }

    _dial_planned();
}

// Answers request at once when a node is connected at its endpoint, or
// when it is stopping, and otherwise dials the endpoint on a thread of its
// own, outside the peer mix and whatever its rest.
void Connections::_answer_or_dial(const DialRequested& request) {
    const scoped_lock lock(m_mutex);
    const auto connected = find_if(m_peers.begin(), m_peers.end(), [&request](const auto& entry) {
        return entry.second.endpoint == request.endpoint;
    });

    AddressDialed answer;

    answer.dial_id = request.dial_id;

    if (m_peers.end() != connected) {
        answer.outcome = Outcome::AlreadyConnected;
        answer.node_id = connected->second.session->node_id();
    } else if (m_stopping) {
        answer.detail = stopping_detail;
    } else {
        m_jobs.start([this, to_dial = request] { _dial_requested(to_dial); });
        return;
    }

    Channel::post(std::move(answer));
}

// Dials the endpoint request names, expecting no node in particular, and
// posts what came of it. The node reached is taken in, as any node dialed
// is; an endpoint where none was is not remembered.
void Connections::_dial_requested(const DialRequested& request) {
    AddressDialed dialed;
    optional<FirstContact::Contact> contact;

    dialed.dial_id = request.dial_id;

    try {
        contact.emplace(_make_first_contact(request.endpoint));
    } catch (const exception& error) {
        lInfo << "Could not reach" << request.endpoint + ":" << error.what();
        dialed.detail = error.what();
        Channel::post(std::move(dialed));
        return;
    }

    const auto node_id = contact->session.node_id();

    dialed.outcome =
        _add_peer(make_shared<PeerSession>(std::move(contact->session)), request.endpoint);

    if (Outcome::Unreached == dialed.outcome) {
        dialed.detail = stopping_detail;
    } else {
        dialed.node_id = node_id;
    }

    Channel::post(std::move(dialed));
}

// Dials endpoint and makes first contact with whichever node proves its
// identity there. Throws, saying why, when none does.
FirstContact::Contact Connections::_make_first_contact(const string& endpoint) {
    const auto connection = make_shared<PeerConnection>(address_of(endpoint), m_limits);
    NodeList own_list;
    SeekList own_seek_list;

    _keep_to_close(connection);

    {
        const scoped_lock lock(m_mutex);
        own_list = m_own_list;
        own_seek_list = m_own_seek_list;
    }

    return m_first_contact.make(connection, own_list, own_seek_list);
}

// Dials endpoint, expecting the node expected there, or any node where it
// is none, and makes first contact. Posts what came of it, and takes the
// node reached in, if it is wanted. Says whether to dial the node's other
// endpoints no more: the node expected was reached, or another was taken
// in.
bool Connections::_try_endpoint(const string& endpoint, const optional<Identifier>& expected) {
    optional<FirstContact::Contact> contact;

    try {
        contact.emplace(_make_first_contact(endpoint));
    } catch (const FirstContact::SignatureFailed& error) {
        // Not posted as a failure: enough of them, while a clock is wrong,
        // would have the node dialed no more once it is right.
        lInfo << "Could not make first contact at" << endpoint + ":" << error.what();
        return false;
    } catch (const exception& error) {
        lInfo << "Could not reach" << endpoint + ":" << error.what();

        // One this closed as it stops says nothing of the node.
        if (expected && !_is_stopping()) {
            Channel::post(ConnectionFailed{*expected, endpoint});
        }

        return false;
    }

    const auto node_id = contact->session.node_id();
    bool was_expected = true;

    if (expected && *expected != node_id) {
        lInfo << endpoint << "answered as" << node_id.to_string() + ", not"
              << expected->to_string();
        Channel::post(ConnectionFailed{*expected, endpoint});
        was_expected = false;
    }

    const auto admitted = Outcome::Connected
                          == _add_peer(make_shared<PeerSession>(std::move(contact->session)),
                                       endpoint);

    return admitted || was_expected;
}

// Takes session, reached at endpoint, in as a node connected, unless it is
// this node, is connected already, or this is stopping, when it is closed.
// A node other than this one proved its identity at endpoint all the same,
// which is posted. Says what came of it: Connected when it was taken in,
// and Unreached when this is stopping.
Outcome Connections::_add_peer(const shared_ptr<PeerSession>& session, const string& endpoint) {
    const auto& node_id = session->node_id();
    const auto node = node_id.to_string();
    const auto is_this_node = node_id == m_own_id;
    auto outcome = Outcome::Connected;
    string_view refusal;

    {
        const scoped_lock lock(m_mutex);

        if (m_stopping) {
            outcome = Outcome::Unreached;
            refusal = stopping_detail;
        } else if (is_this_node) {
            outcome = Outcome::ThisNode;
            refusal = "it is this node";
        } else if (0 != m_peers.count(node)) {
            outcome = Outcome::AlreadyConnected;
            refusal = "it is connected already";
        } else {
            m_peers.emplace(node, Peer{session, endpoint});
            _post_connected();
        }
    }

    if (!is_this_node) {
        Channel::post(ConnectionOpened{node_id, endpoint});
    }

    if (!refusal.empty()) {
        lInfo << "Closing the connection to" << node << "at" << endpoint + ":" << refusal;
        session->close();
        return outcome;
    }

    lInfo << "Connected to" << node << "at" << endpoint;
    return outcome;
}

// Posts the nodes connected now. Called holding m_mutex, so that each list
// goes out in the order the connections changed, and the last is current.
void Connections::_post_connected() const {
    PeersConnected connected;

    for (const auto& [node, peer] : m_peers) {
        connected.node_ids.push_back(peer.session->node_id());
    }

    Channel::post(std::move(connected));
}

// The sessions of the nodes connected whose connections are open. Called
// holding m_mutex.
vector<shared_ptr<PeerSession>> Connections::_open_sessions() const {
    vector<shared_ptr<PeerSession>> open;

    open.reserve(m_peers.size());

    for (const auto& [node, peer] : m_peers) {
        if (peer.session->is_open()) {
            open.push_back(peer.session);
        }
    }

    return open;
}

} // namespace peer
