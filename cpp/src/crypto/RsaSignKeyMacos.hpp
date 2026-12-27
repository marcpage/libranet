#pragma once

#if __APPLE__

#include <string>
#include <string_view>

#include <Security/Security.h>

#include "CFObject.hpp"
#include "ISignKey.hpp"

namespace crypto {

class RsaSignKeyMacos : public ISignKey {
public:
    // cppcheck-suppress duplInheritedMember
    [[nodiscard]] static ISignKey::Ptr from_pem(std::string_view pem);

    RsaSignKeyMacos(SecKeyRef private_key, SecKeyRef public_key);

    [[nodiscard]] Data sign(std::string_view data) const override;
    [[nodiscard]] bool verify(std::string_view data, const Data& signature) const override;

    [[nodiscard]] std::string public_pem() const override;
    [[nodiscard]] std::string private_pem() const override;
    [[nodiscard]] std::string id() const override;
    [[nodiscard]] bool has_private_key() const noexcept override;

    ~RsaSignKeyMacos() override = default;
    RsaSignKeyMacos(RsaSignKeyMacos&&) noexcept = default;
    RsaSignKeyMacos& operator=(RsaSignKeyMacos&&) noexcept = default;

    RsaSignKeyMacos(const RsaSignKeyMacos&) = delete;
    RsaSignKeyMacos& operator=(const RsaSignKeyMacos&) = delete;

private:
    CFObject<SecKeyRef> m_private_key;
    CFObject<SecKeyRef> m_public_key;
};

} // namespace crypto

#endif // __APPLE__
