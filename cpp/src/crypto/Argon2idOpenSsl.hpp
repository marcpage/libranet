#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include <openssl/types.h>

#include "IPasswordHasher.hpp"

namespace crypto {

// Argon2id password hashing, built on OpenSSL, in the PHC string format that
// libargon2 and Python's cryptography package write.
class Argon2idOpenSsl : public IPasswordHasher {
public:
    Argon2idOpenSsl(
        std::uint32_t memory_cost_kib,
        std::uint32_t iterations,
        std::uint32_t parallelism,
        std::size_t salt_length,
        std::size_t hash_length);

    [[nodiscard]] std::string hash_password(std::string_view password) const override;
    [[nodiscard]] bool verify_password(std::string_view password,
                                       std::string_view hash) const override;
    // Throws OpenSslError for a salt under 8 bytes, the least Argon2 takes.
    [[nodiscard]] Data derive_key(std::string_view password, const Data& salt) const override;

    ~Argon2idOpenSsl() override = default;
    Argon2idOpenSsl(Argon2idOpenSsl&&) noexcept = default;
    Argon2idOpenSsl& operator=(Argon2idOpenSsl&&) noexcept = default;

    Argon2idOpenSsl(const Argon2idOpenSsl&) = delete;
    Argon2idOpenSsl& operator=(const Argon2idOpenSsl&) = delete;

private:
    std::uint32_t m_memory_cost_kib;
    std::uint32_t m_iterations;
    std::uint32_t m_parallelism;
    std::size_t m_salt_length;
    std::size_t m_hash_length;
};

} // namespace crypto
