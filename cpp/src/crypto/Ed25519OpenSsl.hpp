#pragma once

#include <cstddef>
#include <string>
#include <string_view>

#include <openssl/evp.h>
#include <openssl/types.h>

#include "ISignKey.hpp"
#include "OpenSsl.hpp"

namespace crypto {

// An Ed25519 key, built on OpenSSL, in PEM as SubjectPublicKeyInfo and PKCS
// #8. A key of small order is refused (HttpApi §11.2).
//
// Mistaken: cppcheck loses the constructors in files `using` the class.
// cppcheck-suppress noConstructor
class Ed25519OpenSsl : public ISignKey {
public:
    using Key = OpenSslKey;

    [[nodiscard]] static ISignKey::Ptr create();
    // On purpose: ISignKey::from_pem() makes a key of either kind.
    // cppcheck-suppress duplInheritedMember
    [[nodiscard]] static ISignKey::Ptr from_pem(std::string_view pem);

    Ed25519OpenSsl();
    Ed25519OpenSsl(Key key, bool has_private);

    [[nodiscard]] Data sign(std::string_view data) const override;
    [[nodiscard]] bool verify(std::string_view data, const Data& signature) const override;

    [[nodiscard]] std::string public_pem() const override;
    [[nodiscard]] std::string private_pem() const override;
    [[nodiscard]] std::string id() const override;
    [[nodiscard]] bool has_private_key() const noexcept override;

    ~Ed25519OpenSsl() override = default;
    Ed25519OpenSsl(Ed25519OpenSsl&&) noexcept = default;
    Ed25519OpenSsl& operator=(Ed25519OpenSsl&&) noexcept = default;

    Ed25519OpenSsl(const Ed25519OpenSsl&) = delete;
    Ed25519OpenSsl& operator=(const Ed25519OpenSsl&) = delete;

private:
    using MessageContext = OpenSslObject<EVP_MD_CTX, EVP_MD_CTX_free>;

    // An Ed25519 signature's size, in bytes.
    static constexpr std::size_t signature_size = 64;

    Key m_key;
    // Mistaken: cppcheck loses the constructors in files `using` the class.
    // cppcheck-suppress uninitMemberVarNoCtor
    bool m_has_private;
};

} // namespace crypto
