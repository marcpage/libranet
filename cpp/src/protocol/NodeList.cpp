#include "NodeList.hpp"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <iterator>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "Body.hpp"
#include "http/Url.hpp"
#include "logger/Logger.hpp"
#include "net/IpAddress.hpp"
#include "storage/Identifier.hpp"
#include "types/Converter.hpp"
#include "types/Json.hpp"

using http::Url;
using net::IpAddress;
using protocol::Body;
using protocol::NodeList;
using std::all_of;
using std::inserter;
using std::invalid_argument;
using std::isalnum;
using std::nullopt;
using std::optional;
using std::pair;
using std::set;
using std::size_t;
using std::string;
using std::string_view;
using std::transform;
using std::vector;
using storage::Identifier;
using types::Converter;
using types::Json;

namespace {

using Entries = NodeList::Entries;

// The host a node names itself by when it does not know the address it is
// reached at (HttpApi §10).
constexpr string_view localhost = "localhost";

// What Body calls one.
constexpr string_view body_kind = "node list";

// Whether host, as Url reads it from an endpoint, is one: an IPv6
// address, which the endpoint names in brackets, or a name or IPv4 address,
// of the characters RFC 3986 §2.3 leaves unreserved.
bool is_host(string_view host) {
    if (host.find(':') != string_view::npos) {
        return IpAddress::try_parse(host).has_value();
    }

    return !host.empty() && all_of(host.begin(), host.end(), [](char character) {
        return isalnum(static_cast<unsigned char>(character)) != 0
               || Url::unreserved.find(character) != string_view::npos;
    });
}

// Whether url names only a scheme, http or https, a host, and a port if any
// (HttpApi §10.6). Url gives a URL with no path the path "/".
bool is_bare_endpoint(const Url& url) {
    const auto scheme = Converter::lower_case(url.scheme());

    return ("http" == scheme || "https" == scheme) && is_host(url.host())
           && url.username().empty() && url.password().empty() && "/" == url.path()
           && url.query().empty() && url.fragment().empty();
}

// The URL endpoint is, or nothing when it is not an endpoint: an http or
// https URL naming a host, and a port if any, and nothing more. Url reads an
// empty port as no port, and "080" as 80, so endpoint is one only as Url
// writes it back, which also refuses a path of "/" and an IPv6 address not in
// brackets.
optional<Url> endpoint_url(string_view endpoint) {
    auto url = Url::try_parse(endpoint);

    if (!url || !is_bare_endpoint(*url)) {
        return nullopt;
    }

    url->set_path("");

    if (url->to_string() != endpoint) {
        return nullopt;
    }

    return url;
}

// Whether host, in a node list received from source, names the sender's
// machine (HttpApi §10.2): localhost always does, and a loopback address
// unless source is one too, when the sender is on this machine, whose
// loopback address it is too.
bool names_sender(string_view host, const optional<IpAddress>& source) {
    if (localhost == Converter::lower_case(host)) {
        return true;
    }

    const auto address = IpAddress::try_parse(host);

    if (!address || !address->is_loopback()) {
        return false;
    }

    return !source || !source->is_loopback();
}

// endpoint, in a node list received from source, with its host replaced by
// source when it names the sender's machine; nothing when it does and source
// is no IP address.
optional<string> resolved_endpoint(const string& endpoint,
                                   const optional<IpAddress>& source) {
    auto url = endpoint_url(endpoint);

    // Every endpoint a list names is a URL, so the first test only guards
    // the second.
    if (!url || !names_sender(url->host(), source)) {
        return endpoint;
    }

    if (!source) {
        return nullopt;
    }

    url->set_host(source->url_host());
    return url->to_string();
}

// What reading a node list left out, logged once for the list: entries that
// name no endpoint or node id, and node ids under a hash algorithm the node
// does not know, which may mean it needs updating. Only the first of each is
// named, so that a list cannot fill the log.
class LeftOut {
public:
    void add_unusable(string_view endpoint, string_view reason);
    void add_unknown_algorithm(string_view algorithm);
    void log() const;

private:
    size_t m_unusable = 0;
    string m_first_unusable;
    size_t m_unknown = 0;
    string m_first_unknown;
};

void LeftOut::add_unusable(string_view endpoint, string_view reason) {
    if (0 == m_unusable) {
        m_first_unusable = string(endpoint) + ": " + string(reason);
    }

    ++m_unusable;
}

void LeftOut::add_unknown_algorithm(string_view algorithm) {
    if (0 == m_unknown) {
        m_first_unknown = algorithm;
    }

    ++m_unknown;
}

void LeftOut::log() const {
    if (m_unusable > 0) {
        lDebug << "Left out" << m_unusable
               << "entries of a node list that name no endpoint or node id, such as"
               << m_first_unusable;
    }

    if (m_unknown > 0) {
        lWarn << "The node may need updating: a node list named" << m_unknown
              << "node ids under hash algorithms it does not know, such as" << m_first_unknown;
    }
}

// Adds the entry naming node_id at endpoint, as a node list holds it, to
// list, or counts it in left_out when it names no endpoint or node id.
void read_entry(NodeList& list, const string& endpoint, const Json& node_id,
                LeftOut& left_out) {
    if (!node_id.is_string()) {
        left_out.add_unusable(endpoint, "its node id is not a string");
        return;
    }

    const auto& text = node_id.string();
    const auto algorithm = Identifier::algorithm_in(text);

    // Counted here, as try_parse() would warn of it on its own.
    if (algorithm && !Identifier::is_supported(*algorithm)) {
        left_out.add_unknown_algorithm(*algorithm);
        return;
    }

    auto identifier = Identifier::try_parse(text);

    if (!identifier) {
        left_out.add_unusable(endpoint, "its node id is not an algorithm and a hash");
        return;
    }

    try {
        list.add(endpoint, std::move(*identifier));
    } catch (const invalid_argument& error) {
        left_out.add_unusable(endpoint, error.what());
    }
}

// The node list json holds. Throws invalid_argument when it is not an
// object holding a "nodes" object.
NodeList from_json(const Json& json) {
    const auto* const nodes = json.find("nodes");

    if (nullptr == nodes || !nodes->is_object()) {
        throw invalid_argument("A node list must be an object holding a \"nodes\" object");
    }

    NodeList list;
    LeftOut left_out;

    for (const auto& [endpoint, node_id] : nodes->object()) {
        read_entry(list, endpoint, node_id, left_out);
    }

    left_out.log();
    return list;
}

// The JSON of the first count of entries, as compact as it is written:
// {"nodes":{"<endpoint>":"<node id>",...}}.
string json_of(const Entries& entries, size_t count) {
    string text = R"({"nodes":{)";

    for (size_t index = 0; index < count; ++index) {
        const auto& entry = entries.at(index);

        if (index > 0) {
            text += ',';
        }

        text += Json(entry.endpoint).to_string();
        text += ':';
        text += Json(entry.node_id.to_string()).to_string();
    }

    return text + "}}";
}

} // namespace

namespace protocol {

NodeList NodeList::from_body(string_view body, size_t decompressed_limit) {
    return from_json(Body::read(body, decompressed_limit, body_kind));
}

NodeList::NodeList(const Identifier& own_id,
                   const vector<string>& own_endpoints) {
    for (const auto& endpoint : own_endpoints) {
        add(endpoint, own_id);
    }
}

void NodeList::add(string endpoint, Identifier node_id) {
    if (!endpoint_url(endpoint)) {
        throw invalid_argument("Not an http or https URL naming a host, and a port: "
                               + endpoint);
    }

    if (!m_endpoints.insert(endpoint).second) {
        return;
    }

    m_entries.push_back({std::move(endpoint), std::move(node_id)});
}

const NodeList::Entries& NodeList::entries() const noexcept {
    return m_entries;
}

set<string> NodeList::endpoints_of(const Identifier& node_id) const {
    set<string> endpoints;

    for (const auto& entry : m_entries) {
        if (entry.node_id == node_id) {
            endpoints.insert(entry.endpoint);
        }
    }

    return endpoints;
}

NodeList NodeList::without(const NodeList& other) const {
    set<pair<string, Identifier>> named;

    transform(other.m_entries.begin(), other.m_entries.end(), inserter(named, named.end()),
              [](const Entry& entry) { return pair(entry.endpoint, entry.node_id); });

    NodeList left;

    for (const auto& entry : m_entries) {
        if (0 == named.count({entry.endpoint, entry.node_id})) {
            left.add(entry.endpoint, entry.node_id);
        }
    }

    return left;
}

NodeList NodeList::resolved(string_view source_address) const {
    const auto source = IpAddress::try_parse(source_address);
    NodeList list;
    size_t left_out = 0;

    for (const auto& entry : m_entries) {
        auto endpoint = resolved_endpoint(entry.endpoint, source);

        if (!endpoint) {
            ++left_out;
            continue;
        }

        list.add(std::move(*endpoint), entry.node_id);
    }

    if (left_out > 0) {
        lDebug << "Left out" << left_out
               << "entries of a node list that name its sender's machine, as it came from no "
                  "IP address to put in their place:"
               << source_address;
    }

    return list;
}

string NodeList::to_string() const {
    return json_of(m_entries, m_entries.size());
}

Body NodeList::body(size_t limit) const {
    return Body::write(body_kind, m_entries.size(), [this](size_t count) {
        return json_of(m_entries, count);
    }, limit);
}

bool operator==(const NodeList::Entry& left, const NodeList::Entry& right) {
    return left.endpoint == right.endpoint && left.node_id == right.node_id;
}

bool operator!=(const NodeList::Entry& left, const NodeList::Entry& right) {
    return !(left == right);
}

bool operator==(const NodeList& left, const NodeList& right) {
    return left.m_entries == right.m_entries;
}

bool operator!=(const NodeList& left, const NodeList& right) {
    return !(left == right);
}

} // namespace protocol
