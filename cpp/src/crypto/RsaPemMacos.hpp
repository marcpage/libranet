#pragma once

#if __APPLE__

#include <cstddef>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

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

    static std::string public_pem(SecKeyRef public_key);
    static std::string private_pem(SecKeyRef private_key);
    [[nodiscard]] static KeyPair from_pem(std::string_view pem);

    RsaPemMacos() = delete;
    ~RsaPemMacos() = delete;
    RsaPemMacos(const RsaPemMacos&) = delete;
    RsaPemMacos& operator=(const RsaPemMacos&) = delete;
    RsaPemMacos(RsaPemMacos&&) = delete;
    RsaPemMacos& operator=(RsaPemMacos&&) = delete;

private:
    static std::pair<bool, bool> _validate_and_classify_pem_label(std::string_view label);
    static std::vector<std::byte> _pkcs1_from(std::string_view label,
                                              const std::vector<std::byte>& der_bytes);
    static CFObject<CFDataRef> _create_cf_data(const std::vector<std::byte>& der_bytes);
    static CFObject<SecKeyRef> _create_sec_key_from_data(CFDataRef data,
                                                         bool is_private);
};

} // namespace crypto

#endif // __APPLE__
