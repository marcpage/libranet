#pragma once

#include <string>
#include <string_view>

#include <openssl/evp.h>
#include <openssl/types.h>

#include "ISignKey.hpp"
#include "OpenSsl.hpp"

namespace crypto {

// RSASSA-PSS with SHA-256, built on OpenSSL: MGF1 over SHA-256, and a salt
// as long as the hash, as Apple's Security framework and the Python node
// sign with.
class RsaSignKeyOpenSsl : public ISignKey {
public:
    // cppcheck-suppress duplInheritedMember
    [[nodiscard]] static ISignKey::Ptr from_pem(std::string_view pem);

    RsaSignKeyOpenSsl(OpenSslKey key, bool has_private);

    [[nodiscard]] Data sign(std::string_view data) const override;
    [[nodiscard]] bool verify(std::string_view data, const Data& signature) const override;

    [[nodiscard]] std::string public_pem() const override;
    [[nodiscard]] std::string private_pem() const override;
    [[nodiscard]] std::string id() const override;
    [[nodiscard]] bool has_private_key() const noexcept override;

    ~RsaSignKeyOpenSsl() override = default;
    RsaSignKeyOpenSsl(RsaSignKeyOpenSsl&&) noexcept = default;
    RsaSignKeyOpenSsl& operator=(RsaSignKeyOpenSsl&&) noexcept = default;

    RsaSignKeyOpenSsl(const RsaSignKeyOpenSsl&) = delete;
    RsaSignKeyOpenSsl& operator=(const RsaSignKeyOpenSsl&) = delete;

private:
    using MessageContext = OpenSslObject<EVP_MD_CTX, EVP_MD_CTX_free>;

    OpenSslKey m_key;
    bool m_has_private;

    static void _use_pss(EVP_PKEY_CTX* context);
};

} // namespace crypto
