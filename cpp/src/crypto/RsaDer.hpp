#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>


namespace crypto {

// RSA keys in DER, between PKCS #1 and SubjectPublicKeyInfo or PKCS #8, the
// forms PEM's "PUBLIC KEY" and "PRIVATE KEY" name. What is read is written
// back byte for byte.
class RsaDer {
public:
    using Data = std::vector<std::byte>;

    // The object identifier of RSA keys, as DER encodes it: rsaEncryption,
    // 1.2.840.113549.1.1.1, from RFC 8017 Appendix A.1.
    static constexpr std::array<std::uint8_t, 9> rsa_encryption{
        0x2A,
        0x86,
        0x48,
        0x86,
        0xF7,
        0x0D,
        0x01,
        0x01,
        0x01,
    };

    [[nodiscard]] static Data spki_from_pkcs1(const Data& pkcs1);
    [[nodiscard]] static Data pkcs8_from_pkcs1(const Data& pkcs1);
    // Each throws std::invalid_argument for what is not an RSA key in DER of
    // that form.
    [[nodiscard]] static Data pkcs1_from_spki(const Data& spki);
    [[nodiscard]] static Data pkcs1_from_pkcs8(const Data& pkcs8);

    RsaDer() = delete;
    ~RsaDer() = delete;
    RsaDer(const RsaDer&) = delete;
    RsaDer& operator=(const RsaDer&) = delete;
    RsaDer(RsaDer&&) = delete;
    RsaDer& operator=(RsaDer&&) = delete;
};

} // namespace crypto
