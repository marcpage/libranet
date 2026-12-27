#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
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
    // What a hash is made with, besides the password.
    struct Parameters {
        std::uint32_t memory_cost_kib = 0;
        std::uint32_t iterations = 0;
        std::uint32_t parallelism = 0;
        Data salt;
    };

    // Read from or written as a PHC string.
    class PhcString {
    public:
        [[nodiscard]] static std::optional<PhcString> parse(std::string_view text);

        PhcString(Parameters parameters, Data hash);

        [[nodiscard]] std::string to_string() const;
        [[nodiscard]] bool matches(std::string_view password) const;

    private:
        // How every PHC string this reads or writes starts: Argon2id, at
        // version 0x13, the only version OpenSSL's Argon2id makes.
        static constexpr std::string_view prefix = "$argon2id$v=19$m=";

        Parameters m_parameters;
        Data m_hash;

        [[nodiscard]] static bool _skip(std::string_view& text, std::string_view expected);
        [[nodiscard]] static std::optional<std::uint32_t> _read_number(std::string_view& text,
                                                                       std::string_view label);
        [[nodiscard]] static std::optional<Data> _read_base64(std::string_view text);
        [[nodiscard]] static std::string _base64(const Data& data);
    };

    std::uint32_t m_memory_cost_kib;
    std::uint32_t m_iterations;
    std::uint32_t m_parallelism;
    std::size_t m_salt_length;
    std::size_t m_hash_length;

    [[nodiscard]] static Data _derive(std::string_view password, const Parameters& parameters,
                                      std::size_t hash_length);
};

} // namespace crypto
