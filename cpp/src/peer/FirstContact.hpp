#pragma once

#include <cstddef>
#include <memory>

#include "PeerConnection.hpp"
#include "PeerSession.hpp"
#include "SeekFulfiller.hpp"
#include "identity/MessageSigner.hpp"
#include "identity/MessageVerifier.hpp"
#include "identity/NodeIdentity.hpp"
#include "protocol/NodeList.hpp"
#include "protocol/SeekList.hpp"
#include "storage/IDataSource.hpp"
#include "types/Constants.hpp"

namespace peer {

// The first-contact exchange, as the client (HandshakeProtocol §3). Any
// thread may use it.
class FirstContact {
public:
    // A signature failed, the node's or this one's, as when either's clock is
    // wrong, which does not show that the node is not there.
    class SignatureFailed : public PeerSession::Unauthenticated {
    public:
        using Unauthenticated::Unauthenticated;
    };

    // seek is nothing when the node sent no seek list that could be read.
    struct Contact {
        PeerSession session;
        protocol::SeekList seek_list;
    };

    // identity must outlive it. A peer's key that is not held is put in store,
    // which must be the one verifier reads keys from. Content a peer sends is
    // kept only if it decompresses to no more than max_decompressed_content_bytes. Throws
    // std::invalid_argument for no store or no fulfiller.
    FirstContact(const identity::NodeIdentity& identity, storage::IDataSource::Ptr store,
                 identity::MessageVerifier verifier, std::shared_ptr<SeekFulfiller> fulfiller,
                 std::size_t max_decompressed_content_bytes = types::max_decompressed_content_size);

    // With whichever node proves its identity over connection. Throws
    // PeerSession::Unauthenticated when none does, which is SignatureFailed
    // where a signature failed; what
    // PeerSession::exchange() and PeerConnection::send() throw; and
    // std::invalid_argument for no connection.
    [[nodiscard]] Contact make(std::shared_ptr<PeerConnection> connection,
                               const protocol::NodeList& own_list,
                               const protocol::SeekList& own_seek_list) const;

private:
    const identity::NodeIdentity* m_identity = nullptr;
    storage::IDataSource::Ptr m_store;
    identity::MessageSigner m_signer;
    identity::MessageVerifier m_verifier;
    std::shared_ptr<SeekFulfiller> m_fulfiller;
    std::size_t m_max_decompressed_content_bytes = 0;
};

} // namespace peer
