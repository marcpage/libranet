#pragma once

#if __APPLE__

#include <cstddef>
#include <string_view>

#include <CommonCrypto/CommonDigest.h>

#include "IHasher.hpp"

namespace crypto {

class Sha256Macos : public IHasher {
public:
    Sha256Macos();

    void update(std::string_view data) override;
    void update(const Data& data) override;
    [[nodiscard]] Data digest(const Data& data) override;
    [[nodiscard]] std::size_t digest_size() const noexcept override;
    [[nodiscard]] std::size_t block_size() const noexcept override;
    [[nodiscard]] Ptr clone() const override;
    void copy_from(const IHasher& other) override;
    void reset() override;

    ~Sha256Macos() override = default;
    Sha256Macos(Sha256Macos&&) noexcept = default;
    Sha256Macos& operator=(Sha256Macos&&) noexcept = default;

    Sha256Macos(const Sha256Macos&) = delete;
    Sha256Macos& operator=(const Sha256Macos&) = delete;

private:
    CC_SHA256_CTX m_context{};
};

} // namespace crypto

#endif // __APPLE__
