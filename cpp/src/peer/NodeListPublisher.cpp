#include "NodeListPublisher.hpp"

#include <cstddef>
#include <exception>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "Parallel.hpp"
#include "PeerSession.hpp"
#include "http/Request.hpp"
#include "http/ResponseCode.hpp"
#include "logger/Logger.hpp"
#include "protocol/NodeList.hpp"
#include "storage/Identifier.hpp"
#include "types/Constants.hpp"

using http::Request;
using http::ResponseCode;
using peer::NodeListPublisher;
using peer::PeerSession;
using protocol::NodeList;
using std::exception;
using std::invalid_argument;
using std::nullopt;
using std::optional;
using std::shared_ptr;
using std::size_t;
using std::string;
using std::to_string;
using std::vector;
using storage::Identifier;
using types::json_content_type;
using types::nodes_path;

namespace {

// own_id, once it is known to have a hash. Throws invalid_argument when it
// has none.
Identifier checked_id(const Identifier& own_id) {
    if (own_id.hash().empty()) {
        throw invalid_argument("A node list publisher needs the id of this node");
    }

    return own_id;
}

// The post of list, as it is sent: JSON, compressed only when it must be to
// stay within the size a list may be (HttpApi §10.6), as the Python node
// sends it, under the type of JSON either way.
Request post_of(const NodeList& list) {
    Request request;

    request.set_method("POST");
    request.set_uri(string(nodes_path));
    request.headers().set("Content-Type", string(json_content_type));
    request.set_body(list.body().text);
    return request;
}

// What is bound for one peer: its session, and the list to post to it.
struct Post {
    shared_ptr<PeerSession> session;
    NodeList list;
};

// Posts what is bound for its peer, and says whether the peer accepted it.
// What fails is logged.
bool post(const Post& bound) {
    const auto told = to_string(bound.list.entries().size()) + " entries to "
                      + bound.session->description();

    try {
        const auto answers = bound.session->exchange({post_of(bound.list)});
        const auto& answer = answers.at(0);

        if (ResponseCode::Status::Accepted == answer.code()) {
            lDebug << "Posted a node list of" << told;
            return true;
        }

        lWarn << "A node list of" << told << "was answered" << answer.status_code();
    } catch (const exception& error) {
        lInfo << "Could not post a node list of" << told << ":" << error.what();
    }

    return false;
}

} // namespace

namespace peer {

NodeListPublisher::NodeListPublisher(const Identifier& own_id,
                                     const vector<string>& own_endpoints)
    : m_own_id(checked_id(own_id))
    , m_own_entries(m_own_id, own_endpoints) {}

optional<NodeList> NodeListPublisher::list_for(const NodeList& added,
                                               const Identifier& node_id) const {
    const auto peer_id = node_id.to_string();
    const auto own_id = m_own_id.to_string();
    auto list = m_own_entries;

    for (const auto& entry : added.entries()) {
        const auto named = entry.node_id.to_string();

        if (named != peer_id && named != own_id) {
            list.add(entry.endpoint, entry.node_id);
        }
    }

    // An entry at one of this node's own endpoints adds nothing.
    if (list.entries().size() == m_own_entries.entries().size()) {
        return nullopt;
    }

    return list;
}

size_t NodeListPublisher::publish(const NodeList& added, const Sessions& sessions) const {
    vector<Post> posts;

    for (const auto& session : sessions) {
        if (!session || !session->is_open()) {
            continue;
        }

        auto list = list_for(added, session->node_id());

        if (list) {
            posts.push_back({session, std::move(*list)});
        }
    }

    return sum_in_parallel(posts, &post);
}

} // namespace peer
