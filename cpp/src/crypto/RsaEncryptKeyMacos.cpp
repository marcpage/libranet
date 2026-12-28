#if __APPLE__

#include "RsaEncryptKeyMacos.hpp"

#include <stdexcept>
#include <string>
#include <string_view>

#include <CoreFoundation/CFData.h>
#include <CoreFoundation/CFError.h>
#include <Security/SecBase.h>
#include <Security/SecKey.h>

#include "CFBytes.hpp"
#include "CFObject.hpp"
#include "IEncryptKey.hpp"

using std::runtime_error;
using std::string;
using std::string_view;

namespace crypto {

RsaEncryptKeyMacos::RsaEncryptKeyMacos(SecKeyRef private_key, SecKeyRef public_key)
    : m_private_key(private_key, CFObject<SecKeyRef>::Policy::Retain)
    , m_public_key(public_key, CFObject<SecKeyRef>::Policy::Retain) {}

IEncryptKey::Data RsaEncryptKeyMacos::encrypt(
    string_view plaintext,
    [[maybe_unused]] const InitializationVector& initialization_vector) const {
    if (!m_public_key) {
        throw runtime_error("RSA public key required for encryption");
    }

    const auto input_data = CFBytes::of(plaintext);

    if (!input_data) {
        throw runtime_error("Failed to create CFData for encryption");
    }

    CFObject<CFErrorRef> error;
    const CFObject<CFDataRef> cipher_data(
        SecKeyCreateEncryptedData(m_public_key, kSecKeyAlgorithmRSAEncryptionOAEPSHA256,
                                  input_data, error.reset_for_output()),
        CFObject<CFDataRef>::Policy::TakeOwnership);

    if (!cipher_data) {
        throw runtime_error("RSA OAEP encryption failed");
    }

    return CFBytes::bytes_in(cipher_data);
}

string RsaEncryptKeyMacos::decrypt(
    const Data& ciphertext,
    [[maybe_unused]] const InitializationVector& initialization_vector) const {
    if (!m_private_key) {
        throw runtime_error("RSA private key required for decryption");
    }

    const auto cipher_data = CFBytes::of(ciphertext);

    if (!cipher_data) {
        throw runtime_error("Failed to create CFData for decryption");
    }

    CFObject<CFErrorRef> error;
    const CFObject<CFDataRef> plain_data(
        SecKeyCreateDecryptedData(m_private_key, kSecKeyAlgorithmRSAEncryptionOAEPSHA256,
                                  cipher_data, error.reset_for_output()),
        CFObject<CFDataRef>::Policy::TakeOwnership);

    if (!plain_data) {
        throw runtime_error("RSA OAEP decryption failed");
    }

    return CFBytes::text_in(plain_data);
}

} // namespace crypto

#endif // __APPLE__
