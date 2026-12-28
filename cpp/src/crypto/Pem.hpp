#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace crypto {

class Pem {
public:
    // A SubjectPublicKeyInfo and a PKCS #8 private key, of any algorithm, and
    // the two halves of an RSA key in PKCS #1.
    static constexpr std::string_view public_key_label = "PUBLIC KEY";
    static constexpr std::string_view private_key_label = "PRIVATE KEY";
    static constexpr std::string_view rsa_public_key_label = "RSA PUBLIC KEY";
    static constexpr std::string_view rsa_private_key_label = "RSA PRIVATE KEY";

    struct Unwrapped {
        std::string label;
        std::vector<std::byte> der_bytes;
    };

    [[nodiscard]] static std::string wrap(std::string_view label,
                                          const std::vector<std::byte>& der_bytes);
    [[nodiscard]] static std::string wrap(std::string_view label, std::string_view der_string);
    [[nodiscard]] static Unwrapped unwrap(std::string_view pem_string);

    Pem() = delete;
    ~Pem() = delete;
    Pem(const Pem&) = delete;
    Pem& operator=(const Pem&) = delete;
    Pem(Pem&&) = delete;
    Pem& operator=(Pem&&) = delete;
};

} // namespace crypto
