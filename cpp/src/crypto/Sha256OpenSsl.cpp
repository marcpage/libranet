#include "Sha256OpenSsl.hpp"

#include <cstddef>
#include <memory>
#include <string_view>

#include <openssl/evp.h>
#include <openssl/types.h>

#include "IHasher.hpp"
#include "OpenSsl.hpp"

using crypto::OpenSslError;
using std::make_unique;
using std::size_t;
using std::string_view;

namespace {

void start(EVP_MD_CTX* context) {
    if (EVP_DigestInit_ex(context, EVP_sha256(), nullptr) != 1) {
        throw OpenSslError("Failed to start SHA-256");
    }
}

// As start(), for a context started before. Given no algorithm, OpenSSL keeps
// the one it has, rather than look it up under a lock every thread shares.
void restart(EVP_MD_CTX* context) {
    if (EVP_DigestInit_ex(context, nullptr, nullptr) != 1) {
        throw OpenSslError("Failed to start SHA-256");
    }
}

void add(EVP_MD_CTX* context, const unsigned char* bytes, size_t size) {
    if (EVP_DigestUpdate(context, bytes, size) != 1) {
        throw OpenSslError("SHA-256 failed");
    }
}

} // namespace

namespace crypto {

Sha256OpenSsl::Sha256OpenSsl() : m_context(EVP_MD_CTX_new()) {
    if (!m_context) {
        throw OpenSslError("Failed to start SHA-256");
    }

    start(m_context.get());
}

void Sha256OpenSsl::update(string_view data) {
    add(m_context.get(), OpenSslBytes::of(data), data.size());
}

void Sha256OpenSsl::update(const Data& data) {
    add(m_context.get(), OpenSslBytes::of(data), data.size());
}

IHasher::Data Sha256OpenSsl::digest(const Data& data) {
    if (!data.empty()) {
        update(data);
    }

    Data result(sha256_digest_size);

    if (EVP_DigestFinal_ex(m_context.get(), OpenSslBytes::of(result), nullptr) != 1) {
        throw OpenSslError("SHA-256 failed");
    }

    restart(m_context.get());
    return result;
}

size_t Sha256OpenSsl::digest_size() const noexcept {
    return sha256_digest_size;
}

size_t Sha256OpenSsl::block_size() const noexcept {
    return sha256_block_size;
}

IHasher::Ptr Sha256OpenSsl::clone() const {
    auto cloned = make_unique<Sha256OpenSsl>();

    if (EVP_MD_CTX_copy_ex(cloned->m_context.get(), m_context.get()) != 1) {
        throw OpenSslError("Failed to copy SHA-256");
    }

    return cloned;
}

void Sha256OpenSsl::copy_from(const IHasher& other) {
    const auto& begun = dynamic_cast<const Sha256OpenSsl&>(other);

    if (EVP_MD_CTX_copy_ex(m_context.get(), begun.m_context.get()) != 1) {
        throw OpenSslError("Failed to copy SHA-256");
    }
}

void Sha256OpenSsl::reset() {
    start(m_context.get());
}

} // namespace crypto
