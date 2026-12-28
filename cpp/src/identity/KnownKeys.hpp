#pragma once

#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>

#include "crypto/ISignKey.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"

namespace identity {

// The public keys of other nodes, by their ids, read from the store and kept
// (HttpApi §11.2). Safe to use from any thread.
class KnownKeys {
public:
    using Key = std::shared_ptr<const crypto::ISignKey>;

    // Throws std::invalid_argument for no store.
    explicit KnownKeys(storage::IDataSource::Ptr store);

    // Nothing when the store does not hold it yet, so that such a signer can
    // be told from one whose signature fails (HandshakeProtocol §2). Throws
    // std::invalid_argument when what the store holds is not node_id's
    // content, or not an Ed25519 public key that is not of small order.
    [[nodiscard]] std::optional<Key> key(const storage::Identifier& node_id);

    ~KnownKeys() = default;

    KnownKeys(const KnownKeys&) = delete;
    KnownKeys& operator=(const KnownKeys&) = delete;
    KnownKeys(KnownKeys&&) = delete;
    KnownKeys& operator=(KnownKeys&&) = delete;

private:
    storage::IDataSource::Ptr m_store;
    std::mutex m_mutex;
    std::map<std::string, Key> m_keys; // By node id; guarded by m_mutex
};

} // namespace identity
