#pragma once

#include <cstddef>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

#include "bundle/Protection.hpp"
#include "crypto/IMultiKey.hpp"
#include "storage/Identifier.hpp"
#include "types/Constants.hpp"

namespace people {

// A person's RSA key pair, as the identity block that keeps it at their
// username's drop holds it (HttpApi §11.3).
class PersonKey {
public:
    // What was opened is no identity. The message never gives the private key.
    class Unusable : public std::runtime_error {
    public:
        using std::runtime_error::runtime_error;
    };

    // Far more than the block of any key, as it is stored or once opened.
    static constexpr std::size_t max_block_bytes = 64 * types::Kilobyte;

    // Reads a block as it is stored, with or without the nonce that ends a
    // drop. Throws std::invalid_argument when key does not open it, as it does
    // not open another person's, and Unusable when it opens to no identity.
    [[nodiscard]] static PersonKey open(std::string_view block,
                                        const bundle::Protection::Key& key);
    // Reads what a block opens to. Throws Unusable, saying why, for what is no
    // identity, or one whose key is under 2048 bits.
    [[nodiscard]] static PersonKey parse(std::string_view text);

    // The person's: what names their public_pem().
    [[nodiscard]] const storage::Identifier& id() const noexcept;
    [[nodiscard]] const std::string& public_pem() const noexcept;
    // Has its private half, to sign and to decrypt with.
    [[nodiscard]] const crypto::IMultiKey& key() const noexcept;
    // When the identity was made, in UTC, such as "2026-10-10T14:03:22Z".
    [[nodiscard]] const std::string& created() const noexcept;
    // Who takes over should this identity be compromised. A fallback has none
    // until it has taken over.
    [[nodiscard]] const std::optional<storage::Identifier>& fallback() const noexcept;
    // Whom this is, or was, a fallback for. An identity that has neither this
    // nor a fallback() is never read.
    [[nodiscard]] const std::optional<storage::Identifier>& fallback_for() const noexcept;

private:
    crypto::IMultiKey::Ptr m_key; // Never null, unless moved from
    std::string m_public_pem;
    storage::Identifier m_id;
    std::string m_created;
    std::optional<storage::Identifier> m_fallback;
    std::optional<storage::Identifier> m_fallback_for;

    PersonKey(crypto::IMultiKey::Ptr key, std::string created,
              std::optional<storage::Identifier> fallback,
              std::optional<storage::Identifier> fallback_for);
};

} // namespace people
