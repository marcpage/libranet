#pragma once

#include <array>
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
    // An Ed25519 public key's size, in bytes, in the raw form of RFC 8032
    // §5.1.2: the y-coordinate of its point, little-endian, with the sign of
    // its x-coordinate in the top bit of the last byte.
    static constexpr std::size_t raw_key_size = 32;
    // What clears the sign of x from the last byte of a raw key.
    static constexpr unsigned char y_mask = 0x7F;
    // The raw keys, in hex, of the eight Ed25519 points of small order: their
    // y-coordinates, with 0 and 1 also as p and p + 1, the encodings of them
    // that are not canonical. As in libsodium, a key is compared with the
    // sign of x cleared, so each matches its points whatever their sign.
    static constexpr std::array<std::string_view, 7> small_order_keys{
        "0000000000000000000000000000000000000000000000000000000000000000", // order 4
        "0100000000000000000000000000000000000000000000000000000000000000", // order 1
        "26e8958fc2b227b045c3f489f2ef98f0d5dfac05d3c63339b13802886d53fc05", // order 8
        "c7176a703d4dd84fba3c0b760d10670f2a2053fa2c39ccc64ec7fd7792ac037a", // order 8
        "ecffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff7f", // order 2
        "edffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff7f", // order 4, as p
        "eeffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff7f", // order 1, as p + 1
    };

    Key m_key;
    // Mistaken: cppcheck loses the constructors in files `using` the class.
    // cppcheck-suppress uninitMemberVarNoCtor
    bool m_has_private;

    [[nodiscard]] static Key _generate();
    [[nodiscard]] static bool _has_small_order(const EVP_PKEY* key);
};

} // namespace crypto
