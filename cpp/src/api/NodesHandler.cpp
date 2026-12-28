#include "NodesHandler.hpp"

#include <cstddef>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "PostedList.hpp"
#include "http/ApiPaths.hpp"
#include "http/Request.hpp"
#include "http/Response.hpp"
#include "http/ResponseCode.hpp"
#include "msg/Channel.hpp"
#include "protocol/NodeList.hpp"
#include "stats/NodeAddresses.hpp"
#include "stats/Recorder.hpp"
#include "storage/Identifier.hpp"
#include "web/ConnectionInfo.hpp"

using api::PostedList;
using http::nodes_path;
using http::Request;
using http::Response;
using http::ResponseCode;
using msg::Channel;
using protocol::NodeList;
using stats::NodeAddresses;
using stats::Recorder;
using std::map;
using std::optional;
using std::size_t;
using std::string;
using std::vector;
using storage::Identifier;
using web::ConnectionInfo;

namespace {

using Source = NodeAddresses::Source;
using Status = ResponseCode::Status;

// How each of sender's own entries of received, the list sent once
// resolved, was learned, by endpoint: advertised where sent names it there
// as it is, and observed where it was resolved to the address the list came
// from. received's other entries, which sender relayed, are left out, as
// are all of them when there is no sender.
map<string, Source> sources_of(const NodeList& sent, const NodeList& received,
                               const optional<Identifier>& sender) {
    map<string, Source> sources;

    if (!sender) {
        return sources;
    }

    const auto as_sent = sent.endpoints_of(*sender);

    for (const auto& endpoint : received.endpoints_of(*sender)) {
        sources[endpoint] = 0 == as_sent.count(endpoint) ? Source::Observed : Source::Advertised;
    }

    return sources;
}

// Tells the node's other parts of the list a peer sent, decompressed to no
// more than max_decompressed_list_bytes, resolved by the address its connection came from;
// or says why it is not one.
void answer_post(size_t max_decompressed_list_bytes, const Request& request, Response& response,
                 const ConnectionInfo& connection) {
    const auto sent =
        PostedList::read<NodeList>(request, response, connection, max_decompressed_list_bytes);

    if (!sent) {
        return;
    }

    auto received = sent->resolved(connection.remote_address().host());
    auto sources = sources_of(*sent, received, connection.node());

    Channel::post(Recorder::NodesReceived{std::move(received), std::move(sources)});
    response.set_status_code(Status::Accepted);
}

} // namespace

namespace api {

NodesHandler::NodesHandler(const Identifier& own_id, const vector<string>& own_endpoints,
                           size_t max_decompressed_list_bytes, size_t max_served_bytes)
    : m_max_decompressed_list_bytes(max_decompressed_list_bytes)
    , m_max_served_bytes(max_served_bytes)
    , m_body(NodeList(own_id, own_endpoints).body(m_max_served_bytes).text) {}

void NodesHandler::set_list(const NodeList& new_list) {
    m_body.set_text(new_list.body(m_max_served_bytes).text);
}

void NodesHandler::operator()(const Request& request, Response& response,
                              const ConnectionInfo& connection) const {
    m_body.serve(nodes_path, request, response, [&] {
        answer_post(m_max_decompressed_list_bytes, request, response, connection);
    });
}

} // namespace api
