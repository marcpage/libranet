#pragma once

#include <cstddef>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"

namespace bundle {

// Text signed with a person's key or a node's (BundleSpecification §5). It
// need not be a bundle. Anyone may sign with a key of their own, so a reader
// also checks that signer() is whoever it expects.
class SignedBundle {
public:
    // The contents are not what the signer signed, or the signer is no key
    // that may sign.
    class Unverified : public std::runtime_error {
    public:
        using std::runtime_error::runtime_error;
    };

    // Reads a bundle's bytes, once decompressed. Throws std::invalid_argument,
    // saying why, for what is not a signed bundle, or is one the node cannot
    // check.
    [[nodiscard]] static SignedBundle parse(std::string_view data);

    // Whose content is the public key. It is only what the bundle says until
    // contents() has checked it.
    [[nodiscard]] const storage::Identifier& signer() const noexcept;
    // The text signed, once its hash and its signature both check. Nothing
    // when store does not hold the signer's key. Throws Unverified, saying
    // why, when either does not check.
    [[nodiscard]] std::optional<std::string> contents(const storage::IDataSource& store) const;

private:
    storage::Identifier m_signer;
    std::string m_contents;
    std::string m_hash;
    std::vector<std::byte> m_signature;

    SignedBundle(storage::Identifier signer, std::string contents, std::string hash,
                 std::vector<std::byte> signature);
};

} // namespace bundle
