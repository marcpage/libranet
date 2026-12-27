#pragma once

#if __APPLE__

#include <cstddef>
#include <string>
#include <string_view>

#include <Security/Security.h>

#include "CFObject.hpp"
#include "IEncryptKey.hpp"
#include "IMultiKey.hpp"
#include "ISignKey.hpp"

namespace crypto {

class RsaMacos : public IMultiKey {
public:
    // cppcheck-suppress duplInheritedMember
    [[nodiscard]] static IMultiKey::Ptr from_pem(std::string_view pem);
    [[nodiscard]] static IMultiKey::Ptr for_bit_size(std::size_t key_bits);

    RsaMacos(SecKeyRef private_key, SecKeyRef public_key);

    [[nodiscard]] ISignKey::Ptr RsaPssSha256() const override;
    [[nodiscard]] IEncryptKey::Ptr RsaOaepSha256() const override;

    [[nodiscard]] std::string public_pem() const override;
    [[nodiscard]] std::string private_pem() const override;
    [[nodiscard]] std::string id() const override;

    ~RsaMacos() override = default;
    RsaMacos(RsaMacos&& other) noexcept = default;
    RsaMacos& operator=(RsaMacos&& other) noexcept = default;

    RsaMacos(const RsaMacos&) = delete;
    RsaMacos& operator=(const RsaMacos&) = delete;

private:
    CFObject<SecKeyRef> m_private_key;
    CFObject<SecKeyRef> m_public_key;

    friend class RsaSignKeyMacos;
    friend class RsaEncryptKeyMacos;
};

} // namespace crypto

#endif // __APPLE__
