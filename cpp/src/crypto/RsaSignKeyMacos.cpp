#if __APPLE__

#include "RsaSignKeyMacos.hpp"

#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>

#include <CoreFoundation/CFData.h>
#include <CoreFoundation/CFError.h>
#include <Security/SecBase.h>
#include <Security/SecKey.h>

#include "CFBytes.hpp"
#include "CFObject.hpp"
#include "ISignKey.hpp"
#include "RsaPemMacos.hpp"

using std::make_unique;
using std::runtime_error;
using std::string;
using std::string_view;

namespace crypto {

// cppcheck-suppress duplInheritedMember
ISignKey::Ptr RsaSignKeyMacos::from_pem(string_view pem) {
    auto [private_key, public_key] = RsaPemMacos::from_pem(pem);

    return make_unique<RsaSignKeyMacos>(private_key.get(), public_key.get());
}

RsaSignKeyMacos::RsaSignKeyMacos(SecKeyRef private_key, SecKeyRef public_key)
    : m_private_key(private_key, CFObject<SecKeyRef>::Policy::Retain)
    , m_public_key(public_key, CFObject<SecKeyRef>::Policy::Retain) {}

ISignKey::Data RsaSignKeyMacos::sign(string_view data) const {
    if (!m_private_key) {
        throw runtime_error("RSA private key required for signing");
    }

    const auto input_data = CFBytes::of(data);

    if (!input_data) {
        throw runtime_error("Failed to create CFData for signing");
    }

    CFObject<CFErrorRef> error;
    const CFObject<CFDataRef> signature_data(
        SecKeyCreateSignature(m_private_key, kSecKeyAlgorithmRSASignatureMessagePSSSHA256,
                              input_data, error.reset_for_output()),
        CFObject<CFDataRef>::Policy::TakeOwnership);

    if (!signature_data) {
        throw runtime_error("RSA PSS signature creation failed");
    }

    return CFBytes::bytes_in(signature_data);
}

bool RsaSignKeyMacos::verify(string_view data, const Data& signature) const {
    if (!m_public_key) {
        throw runtime_error("RSA public key required for verification");
    }

    const auto input_data = CFBytes::of(data);
    const auto signature_data = CFBytes::of(signature);

    if (!input_data || !signature_data) {
        return false;
    }

    CFObject<CFErrorRef> error;

    return SecKeyVerifySignature(m_public_key, kSecKeyAlgorithmRSASignatureMessagePSSSHA256,
                                 input_data, signature_data, error.reset_for_output())
           != 0U;
}

string RsaSignKeyMacos::public_pem() const {
    return RsaPemMacos::public_pem(m_public_key);
}

string RsaSignKeyMacos::private_pem() const {
    return RsaPemMacos::private_pem(m_private_key);
}

string RsaSignKeyMacos::id() const {
    return string(rsa_id);
}

bool RsaSignKeyMacos::has_private_key() const noexcept {
    return m_private_key != nullptr;
}

} // namespace crypto

#endif // __APPLE__
