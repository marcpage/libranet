#include "PeerSession.hpp"

#include <algorithm>
#include <cstddef>
#include <exception>
#include <future>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "PeerConnection.hpp"
#include "http/Request.hpp"
#include "http/Response.hpp"
#include "identity/MessageSigner.hpp"
#include "identity/MessageVerifier.hpp"
#include "logger/Logger.hpp"
#include "net/Address.hpp"
#include "storage/HashPrefix.hpp"
#include "storage/Identifier.hpp"
#include "types/Check.hpp"

using http::Request;
using http::Response;
using identity::MessageSigner;
using identity::MessageVerifier;
using net::Address;
using peer::PeerConnection;
using peer::PeerSession;
using std::exception;
using std::future;
using std::invalid_argument;
using std::nullopt;
using std::optional;
using std::remove_if;
using std::shared_ptr;
using std::size_t;
using std::stable_sort;
using std::string;
using std::string_view;
using std::unique_ptr;
using std::vector;
using storage::HashPrefix;
using storage::Identifier;
using types::Check;

namespace {

// The answer promised, once it comes. Throws Ended, saying why, when the
// connection closes first.
Response received(future<Response>& promised) {
    try {
        return promised.get();
    } catch (const exception& error) {
        throw PeerSession::Ended(error.what());
    }
}

// Why answer cannot be shown to come from the node node_id, as verifier
// finds: nothing when it can.
optional<string> fault_of(const Response& answer, const Identifier& node_id,
                          const MessageVerifier& verifier) {
    optional<MessageVerifier::Signer> signer;

    try {
        signer = verifier.verify(answer);
    } catch (const invalid_argument& error) {
        return string(error.what());
    }

    if (!signer) {
        return string("It is not signed");
    }

    if (signer->node_id != node_id) {
        return "It was signed by " + signer->node_id.to_string();
    }

    if (!signer->verified) {
        return string("The node's key is not held");
    }

    return nullopt;
}

// Ends session, and throws Unauthenticated, unless answer is shown, as
// verifier finds, to come from its node. asked names its request.
void check_answer(const MessageVerifier& verifier, PeerSession& session, const Response& answer,
                  string_view asked) {
    const auto fault = fault_of(answer, session.node_id(), verifier);

    if (!fault) {
        return;
    }

    session.close();
    throw PeerSession::Unauthenticated("The answer to " + string(asked) + " from "
                                       + session.address().to_string() + " is not from "
                                       + session.node_id().to_string() + ": " + *fault);
}

} // namespace

namespace peer {

PeerSession::PeerSession(unique_ptr<PeerConnection> connection, Identifier node_id,
                         MessageSigner signer, MessageVerifier verifier)
    : m_connection(Check::present(std::move(connection), "A session's connection"))
    , m_node_id(std::move(node_id))
    , m_signer(std::move(signer))
    , m_verifier(std::move(verifier)) {
    if (m_node_id.hash().empty()) {
        throw invalid_argument("A session needs the id of the node");
    }
}

vector<Response> PeerSession::exchange(vector<Request> requests) {
    vector<string> asked;
    vector<future<Response>> answers;
    vector<Response> checked;

    // All are signed first, so that one that cannot be leaves none sent.
    for (auto& request : requests) {
        m_signer.sign(request);
    }

    try {
        for (auto& request : requests) {
            asked.push_back(request.request_line());
            answers.push_back(m_connection->send(std::move(request)));
        }
    } catch (const PeerConnection::Closed& error) {
        throw Ended(error.what());
    }

    // Each is checked as it comes, while its signature is fresh.
    for (size_t index = 0; index < answers.size(); ++index) {
        auto answer = received(answers.at(index));

        check_answer(m_verifier, *this, answer, asked.at(index));
        checked.push_back(std::move(answer));
    }

    return checked;
}

optional<Response> PeerSession::try_ask(Request request) {
    auto asked = try_send(std::move(request));

    return asked ? try_receive(std::move(*asked)) : nullopt;
}

optional<PeerSession::Asked> PeerSession::try_send(Request request,
                                                   PeerConnection::Answered answered,
                                                   PeerConnection::Receiving receiving) {
    auto request_line = request.request_line();

    m_signer.sign(request);

    try {
        auto answer = m_connection->send(std::move(request), std::move(answered),
                                         std::move(receiving));

        return Asked{std::move(request_line), std::move(answer)};
    } catch (const PeerConnection::Closed& error) {
        lDebug << "Could not send" << request_line << "to" << description() + ":" << error.what();
    }

    return nullopt;
}

optional<Response> PeerSession::try_receive(Asked asked) {
    try {
        auto answer = received(asked.answer);

        check_answer(m_verifier, *this, answer, asked.request_line);
        return answer;
    } catch (const Ended& error) {
        lDebug << "No answer to" << asked.request_line << "from" << description() + ":"
               << error.what();
    }

    return nullopt;
}

const Identifier& PeerSession::node_id() const noexcept {
    return m_node_id;
}

const Address& PeerSession::address() const noexcept {
    return m_connection->address();
}

string PeerSession::description() const {
    return node_id().to_string() + " at " + address().to_string();
}

bool PeerSession::is_open() const {
    return m_connection->is_open();
}

bool PeerSession::was_turned_away() const {
    return m_connection->was_turned_away();
}

vector<shared_ptr<PeerSession>>
PeerSession::open_by_best_match(vector<shared_ptr<PeerSession>> sessions,
                                const HashPrefix& prefix) {
    const auto is_closed = [](const shared_ptr<PeerSession>& session) {
        return !session || !session->is_open();
    };

    sessions.erase(remove_if(sessions.begin(), sessions.end(), is_closed), sessions.end());
    stable_sort(sessions.begin(), sessions.end(),
                [&prefix](const shared_ptr<PeerSession>& left,
                          const shared_ptr<PeerSession>& right) {
        const auto left_bits = prefix.matching_bits(left->node_id());
        const auto right_bits = prefix.matching_bits(right->node_id());

        if (left_bits != right_bits) {
            return left_bits > right_bits;
        }

        return left->node_id() < right->node_id();
    });
    return sessions;
}

vector<shared_ptr<PeerSession>>
PeerSession::open_by_best_match(vector<shared_ptr<PeerSession>> sessions,
                                const Identifier& identifier) {
    return open_by_best_match(std::move(sessions), HashPrefix::parse(identifier.hash()));
}

void PeerSession::close() {
    m_connection->close();
}

} // namespace peer
