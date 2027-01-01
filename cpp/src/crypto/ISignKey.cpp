#include "ISignKey.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <optional>
#include <stdexcept>
#include <string_view>

#include "DerReader.hpp"
#include "Ed25519OpenSsl.hpp"
#include "Pem.hpp"
#include "RsaDer.hpp"
#include "logger/Logger.hpp"

using Ed25519Key = crypto::Ed25519OpenSsl;

#if __APPLE__
#include "RsaSignKeyMacos.hpp"
using RsaSignKey = crypto::RsaSignKeyMacos;
#else
#include "RsaSignKeyOpenSsl.hpp"
using RsaSignKey = crypto::RsaSignKeyOpenSsl;
#endif

using crypto::DerReader;
using crypto::Pem;
using crypto::RsaDer;
using std::array;
using std::byte;
using std::equal;
using std::invalid_argument;
using std::next;
using std::nullopt;
using std::optional;
using std::ptrdiff_t;
using std::size_t;
using std::string_view;
using std::uint8_t;

namespace {

// The object identifier of Ed25519 keys, as DER encodes it: id-Ed25519,
// 1.3.101.112, from RFC 8410 §3.
constexpr array<uint8_t, 3> ed25519{0x2B, 0x65, 0x70};

// The object identifier of the algorithm a key is for, in a PEM labeled
// "PUBLIC KEY", which holds a SubjectPublicKeyInfo, or "PRIVATE KEY", which
// holds a PKCS #8 private key. Either is a SEQUENCE that holds an
// AlgorithmIdentifier, a SEQUENCE that starts with the identifier; in
// PKCS #8, after an INTEGER, the version. There is none in a PEM of another
// label, or in DER of another shape.
optional<DerReader::Element> algorithm(const Pem::Unwrapped& pem) {
    if (pem.label != Pem::public_key_label && pem.label != Pem::private_key_label) {
        return nullopt;
    }

    const auto& der = pem.der_bytes;

    try {
        size_t offset = 0;
        const auto info = DerReader::read(der, offset, der.size(), DerReader::sequence_tag);

        offset = info.contents_start;

        if (Pem::private_key_label == pem.label) {
            (void)DerReader::read(der, offset, info.end, DerReader::integer_tag);
        }

        const auto identifier = DerReader::read(der, offset, info.end, DerReader::sequence_tag);

        offset = identifier.contents_start;
        return DerReader::read(der, offset, identifier.end, DerReader::object_identifier_tag);
    } catch (const invalid_argument& error) {
        // Not DER, or of another shape.
        lDebug << "Could not read a key's algorithm:" << error.what();
        return nullopt;
    }
}

// Whether the key in the PEM is for the algorithm whose object identifier,
// as DER encodes it, is expected.
template<size_t size>
bool is_for(const Pem::Unwrapped& pem, const array<uint8_t, size>& expected) {
    const auto found = algorithm(pem);

    if (!found || found->end - found->contents_start != size) {
        return false;
    }

    return equal(expected.begin(), expected.end(),
                 next(pem.der_bytes.begin(), static_cast<ptrdiff_t>(found->contents_start)),
                 [](uint8_t wanted, byte held) {
        return byte{wanted} == held;
    });
}

// Whether the PEM holds an RSA key: in PKCS #1, labeled "RSA PRIVATE KEY" or
// "RSA PUBLIC KEY", or in PKCS #8 or SubjectPublicKeyInfo, as rsaEncryption.
bool is_rsa(const Pem::Unwrapped& pem) {
    return Pem::rsa_private_key_label == pem.label || Pem::rsa_public_key_label == pem.label
           || is_for(pem, RsaDer::rsa_encryption);
}

// Whether the PEM holds an Ed25519 key, in PKCS #8 or SubjectPublicKeyInfo.
bool is_ed25519(const Pem::Unwrapped& pem) {
    return is_for(pem, ed25519);
}

} // namespace

namespace crypto {

ISignKey::Ptr ISignKey::Ed25519() {
    return Ed25519Key::create();
}

// The key is read by the reader for its algorithm alone, so that what is
// wrong with a key comes from the reader that knows it.
ISignKey::Ptr ISignKey::from_pem(string_view pem) {
    const auto unwrapped = Pem::unwrap(pem);

    if (is_rsa(unwrapped)) {
        return RsaSignKey::from_pem(pem);
    }

    if (is_ed25519(unwrapped)) {
        return Ed25519Key::from_pem(pem);
    }

    throw invalid_argument("Neither an RSA nor an Ed25519 key, in a PEM labeled "
                           + unwrapped.label);
}

} // namespace crypto
