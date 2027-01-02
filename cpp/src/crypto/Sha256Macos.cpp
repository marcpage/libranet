#if __APPLE__

#include "Sha256Macos.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <memory>
#include <string_view>

#include <CommonCrypto/CommonDigest.h>

#include "IHasher.hpp"

using std::array;
using std::make_unique;
using std::size_t;
using std::string_view;
using std::transform;

namespace {

void start(CC_SHA256_CTX& context) {
    CC_SHA256_Init(&context);
}

} // namespace

namespace crypto {

Sha256Macos::Sha256Macos() {
    start(m_context);
}

void Sha256Macos::update(string_view data) {
    CC_SHA256_Update(&m_context, data.data(), static_cast<CC_LONG>(data.size()));
}

void Sha256Macos::update(const Data& data) {
    CC_SHA256_Update(&m_context, data.data(), static_cast<CC_LONG>(data.size()));
}

IHasher::Data Sha256Macos::digest(const Data& data) {
    if (!data.empty()) {
        update(data);
    }

    array<unsigned char, CC_SHA256_DIGEST_LENGTH> bytes{};
    Data result(bytes.size());

    CC_SHA256_Final(bytes.data(), &m_context);
    start(m_context);
    transform(bytes.begin(), bytes.end(), result.begin(),
              [](unsigned char byte) { return static_cast<std::byte>(byte); });
    return result;
}

size_t Sha256Macos::digest_size() const noexcept {
    return CC_SHA256_DIGEST_LENGTH;
}

size_t Sha256Macos::block_size() const noexcept {
    return CC_SHA256_BLOCK_BYTES;
}

IHasher::Ptr Sha256Macos::clone() const {
    auto cloned = make_unique<Sha256Macos>();

    cloned->m_context = m_context;
    return cloned;
}

void Sha256Macos::copy_from(const IHasher& other) {
    m_context = dynamic_cast<const Sha256Macos&>(other).m_context;
}

void Sha256Macos::reset() {
    start(m_context);
}

} // namespace crypto

#endif // __APPLE__
