#pragma once

#include <future>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "PeerConnection.hpp"
#include "http/Request.hpp"
#include "http/Response.hpp"
#include "identity/MessageSigner.hpp"
#include "identity/MessageVerifier.hpp"
#include "net/Address.hpp"
#include "storage/HashPrefix.hpp"
#include "storage/Identifier.hpp"

namespace peer {

// A connection to one node, once it is known which node it is
// (HandshakeProtocol §3): each request is signed, and an answer the node did
// not sign ends the session (HttpApi §11). Any thread may use it.
class PeerSession {
public:
    // The session is over: its connection closed or failed, or an answer
    // could not be read, or could not be shown to come from the node.
    class Ended : public std::runtime_error {
    public:
        using std::runtime_error::runtime_error;
    };

    // The answer could not be shown to come from the node, so the session
    // ended.
    class Unauthenticated : public Ended {
    public:
        using Ended::Ended;
    };

    // A request sent, whose answer has yet to be checked.
    struct Asked {
        std::string request_line;
        std::future<http::Response> answer;
    };

    // verifier's keys must hold the node's. Throws std::invalid_argument for
    // no connection, or a node_id with no hash.
    PeerSession(std::unique_ptr<PeerConnection> connection, storage::Identifier node_id,
                identity::MessageSigner signer, identity::MessageVerifier verifier);

    // Sends the requests without waiting for each answer, and gives the
    // answers in the same order. Throws Ended once the session is over, which
    // is Unauthenticated for an answer the node did not sign; and
    // std::invalid_argument for a request that cannot be signed or sent, which
    // leaves the session open.
    [[nodiscard]] std::vector<http::Response> exchange(std::vector<http::Request> requests);

    // The answer to request. Nothing once the session is over, as exchange()
    // says, having logged why. Throws std::invalid_argument as it does.
    [[nodiscard]] std::optional<http::Response> try_ask(http::Request request);

    // try_ask() in two steps: sends request, and calls answered, if given, once
    // try_receive() need not wait, and receiving, if given, as the answer comes
    // in, before it is shown to come from the node. Asked may be dropped, to ignore its answer.
    [[nodiscard]] std::optional<Asked> try_send(http::Request request,
                                                PeerConnection::Answered answered = nullptr,
                                                PeerConnection::Receiving receiving = nullptr);
    [[nodiscard]] std::optional<http::Response> try_receive(Asked asked);

    [[nodiscard]] const storage::Identifier& node_id() const noexcept;
    [[nodiscard]] const net::Address& address() const noexcept;
    // "{node id} at {address}", as messages name the node.
    [[nodiscard]] std::string description() const;
    [[nodiscard]] bool is_open() const;
    // Answering with Connection: close, but not with 401, for a signature.
    [[nodiscard]] bool was_turned_away() const;

    // The sessions of sessions still open, those whose node ids best match
    // prefix first. Those that match alike are in the order of their node ids,
    // as in the Python node, so that the same nodes always rank alike.
    [[nodiscard]] static std::vector<std::shared_ptr<PeerSession>>
    open_by_best_match(std::vector<std::shared_ptr<PeerSession>> sessions,
                       const storage::HashPrefix& prefix);
    // By identifier's hash. Throws std::invalid_argument when it has none.
    [[nodiscard]] static std::vector<std::shared_ptr<PeerSession>>
    open_by_best_match(std::vector<std::shared_ptr<PeerSession>> sessions,
                       const storage::Identifier& identifier);

    // Fails every request still waiting.
    void close();

private:
    std::unique_ptr<PeerConnection> m_connection;
    storage::Identifier m_node_id;
    identity::MessageSigner m_signer;
    identity::MessageVerifier m_verifier;
};

} // namespace peer
