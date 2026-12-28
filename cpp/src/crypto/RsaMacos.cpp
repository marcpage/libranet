#if __APPLE__

#include "RsaMacos.hpp"

#include <array>
#include <cstddef>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>

#include <CoreFoundation/CFBase.h>
#include <CoreFoundation/CFDictionary.h>
#include <CoreFoundation/CFError.h>
#include <CoreFoundation/CFNumber.h>
#include <Security/SecBase.h>
#include <Security/SecItem.h>
#include <Security/SecKey.h>

#include "CFObject.hpp"
#include "IEncryptKey.hpp"
#include "IMultiKey.hpp"
#include "ISignKey.hpp"
#include "RsaEncryptKeyMacos.hpp"
#include "RsaPemMacos.hpp"
#include "RsaSignKeyMacos.hpp"

using std::array;
using std::make_unique;
using std::runtime_error;
using std::size_t;
using std::string;
using std::string_view;

namespace crypto {

// cppcheck-suppress duplInheritedMember
IMultiKey::Ptr RsaMacos::from_pem(string_view pem) {
    auto [private_key, public_key] = RsaPemMacos::from_pem(pem);

    return make_unique<RsaMacos>(private_key.get(), public_key.get());
}

IMultiKey::Ptr RsaMacos::for_bit_size(size_t key_bits) {
    const CFObject<CFNumberRef> key_size_number(
        CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt64Type, &key_bits),
        CFObject<CFNumberRef>::Policy::TakeOwnership);
    array<const void*, 2> keys{kSecAttrKeyType, kSecAttrKeySizeInBits};
    array<const void*, 2> values{kSecAttrKeyTypeRSA, key_size_number};
    const CFObject<CFDictionaryRef> parameters(
        CFDictionaryCreate(
            kCFAllocatorDefault,
            keys.data(),
            values.data(),
            static_cast<CFIndex>(keys.size()),
            &kCFTypeDictionaryKeyCallBacks,
            &kCFTypeDictionaryValueCallBacks),
        CFObject<CFDictionaryRef>::Policy::TakeOwnership);

    CFObject<CFErrorRef> error;
    const CFObject<SecKeyRef> private_key(
        SecKeyCreateRandomKey(parameters, error.reset_for_output()),
        CFObject<SecKeyRef>::Policy::TakeOwnership);

    if (!private_key) {
        throw runtime_error("Failed to generate RSA key pair on macOS");
    }

    // Automatically derive the public counterpart from the generated private
    // key
    const CFObject<SecKeyRef> public_key(
        SecKeyCopyPublicKey(private_key),
        CFObject<SecKeyRef>::Policy::TakeOwnership);

    if (!public_key) {
        throw runtime_error("Failed to derive public key from generated RSA private key");
    }

    return make_unique<RsaMacos>(private_key.get(), public_key.get());
}

RsaMacos::RsaMacos(SecKeyRef private_key, SecKeyRef public_key)
    : m_private_key(private_key, CFObject<SecKeyRef>::Policy::Retain)
    , m_public_key(public_key, CFObject<SecKeyRef>::Policy::Retain) {
}

ISignKey::Ptr RsaMacos::RsaPssSha256() const {
    return make_unique<RsaSignKeyMacos>(m_private_key, m_public_key);
}

IEncryptKey::Ptr RsaMacos::RsaOaepSha256() const {
    return make_unique<RsaEncryptKeyMacos>(m_private_key, m_public_key);
}

string RsaMacos::public_pem() const {
    return RsaPemMacos::public_pem(m_public_key);
}

string RsaMacos::private_pem() const {
    return RsaPemMacos::private_pem(m_private_key);
}

string RsaMacos::id() const {
    return "rsa";
}

} // namespace crypto

#endif // __APPLE__
