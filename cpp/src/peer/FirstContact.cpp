#include "FirstContact.hpp"

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "AnsweredList.hpp"
#include "Batches.hpp"
#include "DataPath.hpp"
#include "PeerConnection.hpp"
#include "PeerSession.hpp"
#include "SeekFulfiller.hpp"
#include "http/ApiPaths.hpp"
#include "http/MediaTypes.hpp"
#include "http/Methods.hpp"
#include "http/Request.hpp"
#include "http/Response.hpp"
#include "http/ResponseCode.hpp"
#include "identity/MessageSigner.hpp"
#include "identity/MessageVerifier.hpp"
#include "identity/NodeIdentity.hpp"
#include "logger/Logger.hpp"
#include "msg/Channel.hpp"
#include "net/Address.hpp"
#include "protocol/NodeList.hpp"
#include "protocol/SeekList.hpp"
#include "stats/NodeAddresses.hpp"
#include "stats/Recorder.hpp"
#include "storage/DataStored.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"
#include "storage/Received.hpp"
#include "types/Check.hpp"
#include "types/Constants.hpp"
#include "types/Converter.hpp"

using http::get_method;
using http::json_content_type;
using http::nodes_path;
using http::post_method;
using http::Request;
using http::Response;
using http::ResponseCode;
using http::seek_path;
using identity::MessageSigner;
using identity::MessageVerifier;
using identity::NodeIdentity;
using msg::Channel;
using net::Address;
using peer::AnsweredList;
using peer::Batches;
using peer::DataPath;
using peer::FirstContact;
using peer::PeerConnection;
using peer::PeerSession;
using peer::SeekFulfiller;
using protocol::NodeList;
using protocol::SeekList;
using stats::NodeAddresses;
using stats::Recorder;
using std::back_inserter;
using std::copy_if;
using std::invalid_argument;
using std::nullopt;
using std::optional;
using std::set;
using std::shared_ptr;
using std::size_t;
using std::string;
using std::string_view;
using std::transform;
using std::unique_ptr;
using std::vector;
using storage::DataStored;
using storage::IDataSource;
using storage::Identifier;
using storage::Received;
using storage::store_received;
using types::Check;
using types::Converter;
using types::max_public_key_size;

namespace {

using SignatureFailed = FirstContact::SignatureFailed;
using Source = NodeAddresses::Source;
using Status = ResponseCode::Status;
using Unauthenticated = PeerSession::Unauthenticated;

// This node's key, as peers know it: as store holds it under identity's id,
// once it is shown to be the content the id names, whatever form
// public_pem() gives the key in now; it is sent as it is kept, as a peer
// checks either (HttpApi §7.1). Otherwise public_pem(), where store holds no
// such content.
string own_key(const NodeIdentity& identity, const IDataSource& store) {
    const auto& identifier = identity.id();

    if (const auto stored = store.get(identifier)) {
        if (identifier.content_of(*stored, max_public_key_size)) {
            return Converter::text_of(*stored);
        }
    }

    return identity.public_pem();
}

// Why the answer to asked, from address, does not show which node it is
// from, as a Failure.
template<typename Failure = Unauthenticated>
Failure unauthenticated(string_view asked, const Address& address, string_view why) {
    return Failure("The answer to " + string(asked) + " from " + address.to_string()
                   + " does not show which node it is from: " + string(why));
}

// The answer to request, signed with signer, sent on connection. Throws what
// PeerConnection::send() and its answer throw.
Response answer_to(PeerConnection& connection, const MessageSigner& signer, Request request) {
    signer.sign(request);
    return connection.send(std::move(request)).get();
}

// The node that signed answer, the answer to asked from address, as verifier
// finds. Throws Unauthenticated for an answer that is not signed, and
// SignatureFailed for one whose signature fails.
MessageVerifier::Signer signer_of(const Response& answer, string_view asked,
                                  const Address& address, const MessageVerifier& verifier) {
    optional<MessageVerifier::Signer> signer;

    try {
        signer = verifier.verify(answer);
    } catch (const invalid_argument& error) {
        throw unauthenticated<SignatureFailed>(asked, address, error.what());
    }

    if (!signer) {
        throw unauthenticated(asked, address, "It is not signed");
    }

    return *signer;
}

// The endpoint of entry, from a list sent from source_address, resolved as
// NodeList::resolved() resolves it: nothing when it names the sender's
// machine and source_address is no IP address.
optional<string> resolved_endpoint(const NodeList::Entry& entry, string_view source_address) {
    NodeList alone;

    alone.add(entry.endpoint, entry.node_id);

    const auto resolved = alone.resolved(source_address);

    if (resolved.entries().empty()) {
        return nullopt;
    }

    return resolved.entries().front().endpoint;
}

// sent, the node list the node peer_id sent from source_address, as
// nodes.received posts it: each endpoint resolved by source_address (HttpApi
// §10.2), and those naming own_id, this node, left out. Each of the peer's
// own entries was observed where it was resolved, and advertised where it
// was not; the others were relayed.
Recorder::NodesReceived received_from(const NodeList& sent, const Identifier& peer_id,
                                      const Identifier& own_id, string_view source_address) {
    Recorder::NodesReceived received;
    set<string> named;

    for (const auto& entry : sent.entries()) {
        if (entry.node_id == own_id) {
            continue;
        }

        auto endpoint = resolved_endpoint(entry, source_address);

        // An endpoint named again keeps its first entry, as NodeList does.
        if (!endpoint || !named.insert(*endpoint).second) {
            continue;
        }

        if (entry.node_id == peer_id) {
            received.sources[*endpoint] =
                *endpoint == entry.endpoint ? Source::Advertised : Source::Observed;
        }

        received.nodes.add(std::move(*endpoint), entry.node_id);
    }

    return received;
}

// Keeps in store what the node node_id sent in answer to a request for
// identifier, as it was sent, and posts it as data.stored, from that node,
// once it is shown to be the content, decompressing to no more than
// max_decompressed_content_bytes, unless store holds it already. What is not kept is logged.
void keep(const Identifier& identifier, const Response& answer, const Identifier& node_id,
          const IDataSource& store, size_t max_decompressed_content_bytes) {
    if (answer.code() != Status::Ok) {
        lDebug << node_id.to_string() << "did not send" << identifier.to_string()
               << "but answered" << answer.status_code();
        return;
    }

    const auto body = Converter::bytes_of(answer.body());

    if (Received::WrongContent
        == store_received(store, identifier, body, max_decompressed_content_bytes, node_id)) {
        lInfo << node_id.to_string() << "sent what is not" << identifier.to_string();
    }
}

// Step 7: asks the node of session for each of sought that store does not
// hold, in batches of depth, and keeps what it sends that is the content, no
// more than max_decompressed_content_bytes once decompressed.
void ask_for(PeerSession& session, const vector<Identifier>& sought, const IDataSource& store,
             size_t depth, size_t max_decompressed_content_bytes) {
    vector<Identifier> lacked;

    copy_if(sought.begin(), sought.end(), back_inserter(lacked),
            [&store](const Identifier& identifier) { return !store.has(identifier); });

    for (const auto& batch : Batches::of(lacked, depth)) {
        vector<Request> gets;

        transform(batch.begin(), batch.end(), back_inserter(gets), &DataPath::get);

        const auto answers = session.exchange(std::move(gets));

        for (size_t index = 0; index < answers.size(); ++index) {
            keep(batch.at(index), answers.at(index), session.node_id(), store,
                 max_decompressed_content_bytes);
        }
    }
}

// Steps 6 and 7, unless the node of session has turned this node away, as
// it may in any answer, and so takes no more requests: fulfills seek, the
// list it sent, with fulfiller, then asks it for what own_seek_list names by
// identifier, keeping what decompresses to no more than max_decompressed_content_bytes.
// Throws what PeerSession::exchange() throws, but for the connection having
// closed as the node turned this node away.
void trade(PeerSession& session, const SeekList& seek, const SeekList& own_seek_list,
           SeekFulfiller& fulfiller, const IDataSource& store,
           size_t max_decompressed_content_bytes) {
    try {
        if (session.is_open()) {
            fulfiller.fulfill(session, seek);
        }

        if (session.is_open()) {
            ask_for(session, own_seek_list.data(), store, fulfiller.pipeline_depth(),
                    max_decompressed_content_bytes);
        }
    } catch (const Unauthenticated&) {
        // One the node did not sign does not show that it turned this node
        // away, whatever it says.
        throw;
    } catch (const PeerSession::Ended& error) {
        if (!session.was_turned_away()) {
            throw;
        }

        lDebug << "First contact with" << session.description()
               << "was cut short:" << error.what();
    }
}

// Step 2: fetches the key of node_id, which signed the first answer on
// connection, and keeps it, once it is shown to be the key, and to have
// signed the answer that brought it, in store. Requests are signed with
// signer, and answers checked with verifier. Throws Unauthenticated, keeping
// nothing, where it is not.
void hold_key(const IDataSource& store, const MessageSigner& signer,
              const MessageVerifier& verifier, PeerConnection& connection,
              const Identifier& node_id) {
    auto get = DataPath::get(node_id);
    const auto asked = get.request_line();
    const auto& address = connection.address();
    const auto answer = answer_to(connection, signer, std::move(get));
    const auto key = Converter::bytes_of(answer.body());

    if (answer.code() != Status::Ok
        || !node_id.content_of(key, max_public_key_size)) {
        throw unauthenticated(asked, address, "It did not send the key of " + node_id.to_string());
    }

    // The store holds no key for node_id, or the first answer could have
    // been checked with it, so removing what is put here leaves it as it was.
    store.put(node_id, key);

    try {
        const auto answered_by = signer_of(answer, asked, address, verifier);

        if (answered_by.node_id != node_id) {
            throw unauthenticated(asked, address,
                                  "It was signed by " + answered_by.node_id.to_string()
                                      + ", where the answer before was signed by "
                                      + node_id.to_string());
        }

        if (!answered_by.verified) {
            throw unauthenticated(asked, address, "The node's key is not held");
        }
    } catch (const Unauthenticated&) {
        (void)store.remove(node_id);
        throw;
    }

    Channel::post(DataStored{node_id, node_id, key.size()});
}

// Steps 1 and, where it is needed, 2: the node at the other end of
// connection, once it has been given this node's key, identity's, and has
// shown it holds the key of the node it names, which is fetched into store
// when it is not held. Requests are signed with signer, and answers checked
// with verifier. Throws Unauthenticated where it has not, and SignatureFailed
// where it refuses this node's signature.
Identifier identify(const NodeIdentity& identity, const IDataSource& store,
                    const MessageSigner& signer, const MessageVerifier& verifier,
                    PeerConnection& connection) {
    auto put = DataPath::put(identity.id(), own_key(identity, store));
    const auto asked = put.request_line();
    const auto answer = answer_to(connection, signer, std::move(put));
    const auto answered_by = signer_of(answer, asked, connection.address(), verifier);

    if (Status::Unauthorized == answer.code()) {
        throw SignatureFailed(connection.address().to_string()
                              + " refused this node's signature of " + asked);
    }

    if (!answered_by.verified) {
        hold_key(store, signer, verifier, connection, answered_by.node_id);
    }

    return answered_by.node_id;
}

} // namespace

namespace peer {

FirstContact::FirstContact(const NodeIdentity& identity, IDataSource::Ptr store,
                           MessageVerifier verifier, shared_ptr<SeekFulfiller> fulfiller,
                           size_t max_decompressed_content_bytes)
    : m_identity(&identity)
    , m_store(Check::present(std::move(store), "First contact's store"))
    , m_signer(identity)
    , m_verifier(std::move(verifier))
    , m_fulfiller(Check::present(std::move(fulfiller), "First contact's seek fulfiller"))
    , m_max_decompressed_content_bytes(max_decompressed_content_bytes) {}

FirstContact::Contact FirstContact::make(unique_ptr<PeerConnection> connection,
                                         const NodeList& own_list,
                                         const SeekList& own_seek_list) const {
    connection = Check::present(std::move(connection), "First contact's connection");

    const auto node_id = identify(*m_identity, *m_store, m_signer, m_verifier, *connection);
    PeerSession session(std::move(connection), node_id, m_signer, m_verifier);

    // Steps 3 to 5. The peer's answer to the list posted tells nothing that
    // first contact needs.
    const auto answers = session.exchange({
        Request::make(post_method, string(nodes_path), own_list.body().text, json_content_type),
        Request::make(get_method, string(seek_path)),
        Request::make(get_method, string(nodes_path)),
    });

    const auto max_decompressed_list_bytes = m_fulfiller->max_decompressed_list_bytes();

    if (const auto nodes = AnsweredList::read<NodeList>(answers.at(2), max_decompressed_list_bytes,
                                                        NodeList::kind, session.description())) {
        auto received =
            received_from(*nodes, node_id, m_identity->id(), session.address().host());

        if (!received.nodes.entries().empty()) {
            Channel::post(std::move(received));
        }
    }

    auto seek = m_fulfiller->seek_list_in(answers.at(1), session).value_or(SeekList());

    trade(session, seek, own_seek_list, *m_fulfiller, *m_store, m_max_decompressed_content_bytes);
    return {std::move(session), std::move(seek)};
}

} // namespace peer
