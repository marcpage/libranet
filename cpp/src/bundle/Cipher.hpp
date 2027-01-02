#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include "crypto/IEncryptKey.hpp"

namespace bundle {

// The cipher of parts and password-protected bundles, AES-256-CBC, and how the
// name of either says its IV (BundleSpecification §6.1, §7.1).
class Cipher {
public:
    using Data = std::vector<std::byte>;

    // What comes before an IV named after a cipher.
    static constexpr std::string_view initialization_vector_prefix = "-IV:";

    [[nodiscard]] static crypto::IEncryptKey::Ptr with_key(const Data& key);
    // The IV that option names: initialization_vector_prefix and hex. All
    // zeros for an empty option. Throws std::invalid_argument, naming it as
    // what, for hex that is not an IV's.
    [[nodiscard]] static Data initialization_vector_of(std::string_view option,
                                                       const std::string& what);

    Cipher() = delete;
    ~Cipher() = delete;
    Cipher(const Cipher&) = delete;
    Cipher& operator=(const Cipher&) = delete;
    Cipher(Cipher&&) = delete;
    Cipher& operator=(Cipher&&) = delete;
};

} // namespace bundle
