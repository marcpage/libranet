#pragma once

#include <cstddef>
#include <string_view>

#include <openssl/evp.h>
#include <openssl/types.h>

#include "IHasher.hpp"
#include "OpenSsl.hpp"

namespace crypto {

// SHA-256, built on OpenSSL.
class Sha256OpenSsl : public IHasher {
public:
    Sha256OpenSsl();

    void update(std::string_view data) override;
    void update(const Data& data) override;
    [[nodiscard]] Data digest(const Data& data) override;
    [[nodiscard]] std::size_t digest_size() const noexcept override;
    [[nodiscard]] std::size_t block_size() const noexcept override;
    [[nodiscard]] Ptr clone() const override;
    void reset() override;

    ~Sha256OpenSsl() override = default;
    Sha256OpenSsl(Sha256OpenSsl&&) noexcept = default;
    Sha256OpenSsl& operator=(Sha256OpenSsl&&) noexcept = default;

    Sha256OpenSsl(const Sha256OpenSsl&) = delete;
    Sha256OpenSsl& operator=(const Sha256OpenSsl&) = delete;

private:
    using Context = OpenSslObject<EVP_MD_CTX, EVP_MD_CTX_free>;

    // SHA-256's sizes, in bytes.
    static constexpr std::size_t sha256_digest_size = 32;
    static constexpr std::size_t sha256_block_size = 64;

    Context m_context;

    void _start();
    void _add(const unsigned char* bytes, std::size_t size);
};

} // namespace crypto
