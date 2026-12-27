#pragma once

#include <cstddef>
#include <string>
#include <string_view>

#include <openssl/types.h>

#include "IEncryptKey.hpp"
#include "IMultiKey.hpp"
#include "ISignKey.hpp"
#include "OpenSsl.hpp"

namespace crypto {

// An RSA key, built on OpenSSL, which signs and encrypts. The keys it gives
// for each share its one OpenSSL key.
// cppcheck-suppress noConstructor
class RsaOpenSsl : public IMultiKey {
public:
    // cppcheck-suppress duplInheritedMember
    [[nodiscard]] static IMultiKey::Ptr from_pem(std::string_view pem);
    [[nodiscard]] static IMultiKey::Ptr for_bit_size(std::size_t key_bits);

    RsaOpenSsl(OpenSslKey key, bool has_private);

    [[nodiscard]] ISignKey::Ptr RsaPssSha256() const override;
    [[nodiscard]] IEncryptKey::Ptr RsaOaepSha256() const override;

    [[nodiscard]] std::string public_pem() const override;
    [[nodiscard]] std::string private_pem() const override;
    [[nodiscard]] std::string id() const override;

    ~RsaOpenSsl() override = default;
    RsaOpenSsl(RsaOpenSsl&& other) noexcept = default;
    RsaOpenSsl& operator=(RsaOpenSsl&& other) noexcept = default;

    RsaOpenSsl(const RsaOpenSsl&) = delete;
    RsaOpenSsl& operator=(const RsaOpenSsl&) = delete;

private:
    OpenSslKey m_key;
    // Mistaken: cppcheck loses the constructors in files `using` the class.
    // cppcheck-suppress uninitMemberVarNoCtor
    bool m_has_private;

    [[nodiscard]] OpenSslKey _shared() const;
};

} // namespace crypto
