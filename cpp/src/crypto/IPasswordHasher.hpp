#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace crypto {

class IPasswordHasher {
public:
    using Ptr = std::unique_ptr<IPasswordHasher>;
    using Data = std::vector<std::byte>;

    [[nodiscard]] static Ptr Argon2id(
        std::uint32_t memory_cost_kib,
        std::uint32_t iterations,
        std::uint32_t parallelism,
        std::size_t salt_length,
        std::size_t hash_length);

    [[nodiscard]] virtual std::string hash_password(std::string_view password) const = 0;
    [[nodiscard]] virtual bool verify_password(std::string_view password,
                                               std::string_view hash) const = 0;
    // The hash_length bytes that password and salt always make, at this
    // hasher's costs. salt may be of any length the algorithm takes, whatever
    // salt_length is.
    [[nodiscard]] virtual Data derive_key(std::string_view password, const Data& salt) const = 0;

    virtual ~IPasswordHasher() = default;
    IPasswordHasher(IPasswordHasher&&) noexcept = default;
    IPasswordHasher& operator=(IPasswordHasher&&) noexcept = default;

    IPasswordHasher(const IPasswordHasher&) = delete;
    IPasswordHasher& operator=(const IPasswordHasher&) = delete;

protected:
    IPasswordHasher() = default;
};

} // namespace crypto
