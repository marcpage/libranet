#if __APPLE__

#include "RsaPemMacos.hpp"

#include <array>
#include <cstddef>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <CoreFoundation/CFBase.h>
#include <CoreFoundation/CFData.h>
#include <CoreFoundation/CFDictionary.h>
#include <CoreFoundation/CFError.h>
#include <CoreFoundation/CFString.h>
#include <Security/SecBase.h>
#include <Security/SecItem.h>
#include <Security/SecKey.h>

#include "CFBytes.hpp"
#include "CFObject.hpp"
#include "Pem.hpp"
#include "RsaDer.hpp"

using crypto::CFBytes;
using crypto::CFObject;
using crypto::Pem;
using crypto::RsaDer;
using std::array;
using std::byte;
using std::invalid_argument;
using std::pair;
using std::runtime_error;
using std::size_t;
using std::string;
using std::string_view;
using std::vector;

namespace {

pair<bool, bool> validate_and_classify_pem_label(string_view label) {
    const bool is_private = (Pem::private_key_label == label
                             || Pem::rsa_private_key_label == label);
    const bool is_public = (Pem::public_key_label == label || Pem::rsa_public_key_label == label);

    if (!is_private && !is_public) {
        throw invalid_argument("Unsupported or unrecognized PEM label: "
                               + string(label));
    }

    return {is_private, is_public};
}

// Apple reads an RSA key only in PKCS #1, which "RSA PUBLIC KEY" and
// "RSA PRIVATE KEY" name, so it is first taken out of the forms that
// "PUBLIC KEY" and "PRIVATE KEY" name.
vector<byte> pkcs1_from(string_view label, const vector<byte>& der_bytes) {
    if (Pem::public_key_label == label) {
        return RsaDer::pkcs1_from_spki(der_bytes);
    }

    if (Pem::private_key_label == label) {
        return RsaDer::pkcs1_from_pkcs8(der_bytes);
    }

    return der_bytes;
}

CFObject<CFDataRef> create_cf_data(const vector<byte>& der_bytes) {
    auto data = CFBytes::of(der_bytes);

    if (!data) {
        throw runtime_error("Failed to create CFData from PEM DER bytes");
    }

    return data;
}

CFObject<SecKeyRef> create_sec_key_from_data(CFDataRef data, bool is_private) {
    // How much of the error's description is shown, in bytes as UTF-8, with
    // the null that ends it.
    constexpr size_t most_description_bytes = 256;
    CFTypeRef key_class = is_private ? kSecAttrKeyClassPrivate : kSecAttrKeyClassPublic;
    array<const void*, 2> keys{kSecAttrKeyType, kSecAttrKeyClass};
    array<const void*, 2> values{kSecAttrKeyTypeRSA, key_class};

    const CFObject<CFDictionaryRef> attributes(CFDictionaryCreate(
                                                   kCFAllocatorDefault,
                                                   keys.data(),
                                                   values.data(),
                                                   static_cast<CFIndex>(keys.size()),
                                                   &kCFTypeDictionaryKeyCallBacks,
                                                   &kCFTypeDictionaryValueCallBacks),
                                               CFObject<CFDictionaryRef>::Policy::TakeOwnership);

    CFObject<CFErrorRef> error;
    CFObject<SecKeyRef> created_key(SecKeyCreateWithData(data,
                                                         attributes, error.reset_for_output()),
                                    CFObject<SecKeyRef>::Policy::TakeOwnership);

    if (!created_key) {
        string error_message = "Failed to create SecKey from PEM data";

        if (error) {
            const CFObject<CFStringRef> description(CFErrorCopyDescription(error),
                                                    CFObject<CFStringRef>::Policy::TakeOwnership);

            if (description) {
                array<char, most_description_bytes> text{};

                if (CFStringGetCString(description, text.data(),
                                       static_cast<CFIndex>(text.size()),
                                       kCFStringEncodingUTF8)
                    != 0U) {
                    error_message += ": ";
                    error_message += text.data();
                }
            }
        }

        throw runtime_error(error_message);
    }

    return created_key;
}

} // namespace

namespace crypto {

string RsaPemMacos::public_pem(SecKeyRef public_key) {
    if (nullptr == public_key) {
        throw runtime_error("RSA public key not available");
    }

    CFObject<CFErrorRef> error;
    const CFObject<CFDataRef> data(
        SecKeyCopyExternalRepresentation(public_key, error.reset_for_output()),
        CFObject<CFDataRef>::Policy::TakeOwnership);

    if (!data) {
        throw runtime_error("Failed to copy external representation of public key");
    }

    // Apple gives an RSA key in PKCS #1, which "PUBLIC KEY" does not name.
    return Pem::wrap(Pem::public_key_label, RsaDer::spki_from_pkcs1(CFBytes::bytes_in(data)));
}

string RsaPemMacos::private_pem(SecKeyRef private_key) {
    if (nullptr == private_key) {
        throw runtime_error("RSA private key not available");
    }

    CFObject<CFErrorRef> error;
    const CFObject<CFDataRef> data(
        SecKeyCopyExternalRepresentation(private_key, error.reset_for_output()),
        CFObject<CFDataRef>::Policy::TakeOwnership);

    if (!data) {
        throw runtime_error(
            "Failed to copy external representation of private key");
    }

    // Apple gives an RSA key in PKCS #1, which "PRIVATE KEY" does not name.
    return Pem::wrap(Pem::private_key_label, RsaDer::pkcs8_from_pkcs1(CFBytes::bytes_in(data)));
}

RsaPemMacos::KeyPair RsaPemMacos::from_pem(string_view pem) {
    auto [label, der_bytes] = Pem::unwrap(pem);
    auto [is_private, is_public] = validate_and_classify_pem_label(label);
    const auto data = create_cf_data(pkcs1_from(label, der_bytes));
    CFObject<SecKeyRef> created_key = create_sec_key_from_data(data, is_private);
    CFObject<SecKeyRef> private_key;
    CFObject<SecKeyRef> public_key;

    if (is_private) {
        private_key = std::move(created_key);
        public_key.reset(SecKeyCopyPublicKey(private_key),
                         CFObject<SecKeyRef>::Policy::TakeOwnership);
    } else {
        public_key = std::move(created_key);
    }

    return {std::move(private_key), std::move(public_key)};
}

} // namespace crypto

#endif // __APPLE__
