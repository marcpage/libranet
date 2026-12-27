#pragma once

#if __APPLE__

#include <cstddef>
#include <string>
#include <string_view>

#include <CoreFoundation/CoreFoundation.h>
#include <Security/Security.h>

#include "CFObject.hpp"

namespace crypto {

class RsaPemMacos {
public:
    struct KeyPair {
        CFObject<SecKeyRef> private_key;
        CFObject<SecKeyRef> public_key;
    };

    [[nodiscard]] static std::string public_pem(SecKeyRef public_key);
    [[nodiscard]] static std::string private_pem(SecKeyRef private_key);
    [[nodiscard]] static KeyPair from_pem(std::string_view pem);

    RsaPemMacos() = delete;
    ~RsaPemMacos() = delete;
    RsaPemMacos(const RsaPemMacos&) = delete;
    RsaPemMacos& operator=(const RsaPemMacos&) = delete;
    RsaPemMacos(RsaPemMacos&&) = delete;
    RsaPemMacos& operator=(RsaPemMacos&&) = delete;
};

} // namespace crypto

#endif // __APPLE__
