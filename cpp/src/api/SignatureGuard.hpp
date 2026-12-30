#pragma once

#include <cstddef>
#include <list>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>

#include "http/Request.hpp"
#include "http/Response.hpp"
#include "identity/MessageSigner.hpp"
#include "identity/MessageVerifier.hpp"
#include "storage/Identifier.hpp"
#include "web/ConnectionInfo.hpp"
#include "web/Server.hpp"

namespace api {

// Stands in front of the node's handlers: checks the signature on each
// request, and signs each answer as the node (HttpApi §11, HandshakeProtocol
// §2.1, §3.2, §5.3).
// cppcheck-suppress noConstructor
class SignatureGuard {
public:
    using Handler = web::Server::RequestHandler;

    // And the least it may be, as the Python node's (HttpApi §11.1).
    static constexpr std::size_t default_provisional_trust_attempts = 3;
    static constexpr std::size_t min_provisional_trust_attempts = 2;
    // Signers whose keys are not held yet whose requests are counted, as the
    // Python node counts them; the one seen least recently is forgotten first.
    static constexpr std::size_t default_max_tracked_signers = 4'096;

    // Throws std::invalid_argument for provisional_trust_attempts less than
    // min_provisional_trust_attempts, or no max_tracked_signers.
    SignatureGuard(identity::MessageVerifier verifier, identity::MessageSigner signer,
                   std::size_t provisional_trust_attempts = default_provisional_trust_attempts,
                   std::size_t max_tracked_signers = default_max_tracked_signers);

    // To be registered with the server in handler's place; this must outlive
    // it. What handler or the store throws is thrown on.
    [[nodiscard]] Handler in_front_of(Handler handler);

    // For a handler behind one, of a request that must be attributed to a
    // node, an upload or a published list: whether it is signed, though the
    // signer's key may not be held yet. When it is not, it has been answered
    // 401 (HandshakeProtocol §2.1).
    [[nodiscard]] static bool accept_or_answer(const http::Request& request,
                                               http::Response& response);

    ~SignatureGuard() = default;

    SignatureGuard(const SignatureGuard&) = delete;
    SignatureGuard& operator=(const SignatureGuard&) = delete;
    SignatureGuard(SignatureGuard&&) = delete;
    SignatureGuard& operator=(SignatureGuard&&) = delete;

private:
    // By node id, least recently seen first.
    using Attempts = std::list<std::pair<std::string, std::size_t>>;

    identity::MessageVerifier m_verifier;
    identity::MessageSigner m_signer;
    // Mistaken: cppcheck loses the constructors in files `using` the class.
    // cppcheck-suppress-begin uninitMemberVarNoCtor
    std::size_t m_provisional_trust_attempts;
    std::size_t m_max_tracked_signers;
    // cppcheck-suppress-end uninitMemberVarNoCtor
    std::mutex m_mutex;
    Attempts m_attempts;                                           // Guarded by m_mutex
    std::unordered_map<std::string, Attempts::iterator> m_signers; // Guarded by m_mutex

    void _serve(const Handler& handler, const http::Request& request, http::Response& response,
                web::ConnectionInfo& connection);
    [[nodiscard]] bool _verify_or_answer(const http::Request& request, http::Response& response,
                                         web::ConnectionInfo& connection);
    [[nodiscard]] std::size_t _attempt(const storage::Identifier& node_id);
    void _forget(const storage::Identifier& node_id);
};

} // namespace api
