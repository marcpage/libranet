#pragma once

#include <cstddef>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "crypto/IEncryptKey.hpp"

namespace bundle {

// A block encrypted for one person (BundleSpecification §8), whom it does not
// name. It may hold any bytes: a bundle's JSON, a signed bundle, or neither.
class PersonProtection {
public:
    // The block is encrypted for someone else.
    class WrongKey : public std::runtime_error {
    public:
        using std::runtime_error::runtime_error;
    };

    // What content is stored as, encrypted for whoever public_key, an
    // IMultiKey's RsaOaepSha256(), belongs to. Never the same twice. Throws
    // std::invalid_argument for a key too small to be a person's.
    [[nodiscard]] static std::string protect(std::string_view content,
                                             const crypto::IEncryptKey& public_key);

    // Reads one as it is stored, with or without the nonce that ends a drop.
    // Throws std::invalid_argument, saying why, for what is not encrypted for
    // a person, or is in a way the node does not know.
    [[nodiscard]] static PersonProtection parse(std::string_view data);

    // What was encrypted, once decompressed. Throws WrongKey when private_key
    // is not the person's, and std::invalid_argument when it is, but what it
    // opens is damaged, or decompresses to more than limit bytes.
    [[nodiscard]] std::string open(const crypto::IEncryptKey& private_key,
                                   std::size_t limit) const;

private:
    using Data = std::vector<std::byte>;

    Data m_ciphertext;
    Data m_wrapped_key; // Encrypted with the person's public key

    PersonProtection(Data ciphertext, Data wrapped_key);
};

} // namespace bundle
