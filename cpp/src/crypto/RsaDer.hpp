#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <stdexcept>
#include <vector>

#include "DerReader.hpp"
#include "types/Constants.hpp"

namespace crypto {

// RSA keys in DER, between PKCS #1 and SubjectPublicKeyInfo or PKCS #8, the
// forms PEM's "PUBLIC KEY" and "PRIVATE KEY" name. What is read is written
// back byte for byte.
class RsaDer {
public:
    using Data = std::vector<std::byte>;

    // The object identifier of RSA keys, as DER encodes it: rsaEncryption,
    // 1.2.840.113549.1.1.1, from RFC 8017 Appendix A.1.
    static constexpr std::array<std::uint8_t, 9> rsa_encryption{
        0x2A,
        0x86,
        0x48,
        0x86,
        0xF7,
        0x0D,
        0x01,
        0x01,
        0x01,
    };

    [[nodiscard]] static Data spki_from_pkcs1(const Data& pkcs1);
    [[nodiscard]] static Data pkcs8_from_pkcs1(const Data& pkcs1);
    // Each throws std::invalid_argument for what is not an RSA key in DER of
    // that form.
    [[nodiscard]] static Data pkcs1_from_spki(const Data& spki);
    [[nodiscard]] static Data pkcs1_from_pkcs8(const Data& pkcs8);

    RsaDer() = delete;
    ~RsaDer() = delete;
    RsaDer(const RsaDer&) = delete;
    RsaDer& operator=(const RsaDer&) = delete;
    RsaDer(RsaDer&&) = delete;
    RsaDer& operator=(RsaDer&&) = delete;

private:
    // NULL, the parameters of rsaEncryption, as RFC 3279 requires.
    static constexpr std::array<std::uint8_t, 2> null_parameters{0x05, 0x00};
    // PKCS #8's version: the INTEGER 0.
    static constexpr std::array<std::uint8_t, 3> pkcs8_version{0x02, 0x01, 0x00};

    [[nodiscard]] static Data _rsa_algorithm();
    [[nodiscard]] static Data _element(std::byte tag, const Data& octets);
    template<std::size_t size>
    static void _append(Data& der, const std::array<std::uint8_t, size>& bytes);
    template<std::size_t size>
    [[nodiscard]] static bool _holds(const Data& der, const DerReader::Element& found,
                                     const std::array<std::uint8_t, size>& bytes);
    [[nodiscard]] static Data _contents(const Data& der, std::size_t start, std::size_t end);
};

inline RsaDer::Data RsaDer::spki_from_pkcs1(const Data& pkcs1) {
    Data bits{std::byte{0x00}}; // No bits of the last byte go unused.
    auto info = _rsa_algorithm();

    bits.insert(bits.end(), pkcs1.begin(), pkcs1.end());

    const auto bit_string = _element(DerReader::bit_string_tag, bits);

    info.insert(info.end(), bit_string.begin(), bit_string.end());
    return _element(DerReader::sequence_tag, info);
}

inline RsaDer::Data RsaDer::pkcs8_from_pkcs1(const Data& pkcs1) {
    const auto algorithm = _rsa_algorithm();
    Data info;

    _append(info, pkcs8_version);
    info.insert(info.end(), algorithm.begin(), algorithm.end());

    const auto octet_string = _element(DerReader::octet_string_tag, pkcs1);

    info.insert(info.end(), octet_string.begin(), octet_string.end());
    return _element(DerReader::sequence_tag, info);
}

inline RsaDer::Data RsaDer::pkcs1_from_spki(const Data& spki) {
    std::size_t offset = 0;
    const auto info = DerReader::read(spki, offset, spki.size(), DerReader::sequence_tag);

    if (offset != spki.size()) {
        throw std::invalid_argument("Bytes after the SubjectPublicKeyInfo");
    }

    offset = info.start;

    const auto algorithm = DerReader::read(spki, offset, info.end, DerReader::sequence_tag);
    const auto bits = DerReader::read(spki, offset, info.end, DerReader::bit_string_tag);

    if (_contents(spki, algorithm.begin, algorithm.end) != _rsa_algorithm()) {
        throw std::invalid_argument("Not an RSA public key");
    }

    if (offset != info.end || bits.start == bits.end || spki.at(bits.start) != std::byte{0x00}) {
        throw std::invalid_argument("Not a SubjectPublicKeyInfo public key");
    }

    return _contents(spki, bits.start + 1, bits.end);
}

inline RsaDer::Data RsaDer::pkcs1_from_pkcs8(const Data& pkcs8) {
    std::size_t offset = 0;
    const auto info = DerReader::read(pkcs8, offset, pkcs8.size(), DerReader::sequence_tag);

    if (offset != pkcs8.size()) {
        throw std::invalid_argument("Bytes after the PKCS #8 private key");
    }

    offset = info.start;

    const auto version = DerReader::read(pkcs8, offset, info.end, DerReader::integer_tag);
    const auto algorithm = DerReader::read(pkcs8, offset, info.end, DerReader::sequence_tag);
    const auto key = DerReader::read(pkcs8, offset, info.end, DerReader::octet_string_tag);

    if (_contents(pkcs8, algorithm.begin, algorithm.end) != _rsa_algorithm()) {
        throw std::invalid_argument("Not an RSA private key");
    }

    // Attributes, after the key, are refused: nothing here writes them.
    if (!_holds(pkcs8, version, pkcs8_version)
        || offset != info.end) {
        throw std::invalid_argument("Not a PKCS #8 private key");
    }

    return _contents(pkcs8, key.start, key.end);
}

// The AlgorithmIdentifier of an RSA key.
inline RsaDer::Data RsaDer::_rsa_algorithm() {
    Data identifier;

    _append(identifier, rsa_encryption);

    auto algorithm = _element(DerReader::object_identifier_tag, identifier);

    _append(algorithm, null_parameters);
    return _element(DerReader::sequence_tag, algorithm);
}

// The DER element of tag around octets, its contents, with its length as short
// as it can be.
inline RsaDer::Data RsaDer::_element(std::byte tag, const Data& octets) {
    Data der{tag};
    const auto size = octets.size();

    if (size < DerReader::long_length) {
        der.push_back(static_cast<std::byte>(size));
    } else {
        std::size_t length_bytes = 0;

        for (auto rest = size; rest > 0; rest >>= types::bits_per_byte) {
            ++length_bytes;
        }

        der.push_back(static_cast<std::byte>(DerReader::long_length | length_bytes));

        for (auto index = length_bytes; index-- > 0;) {
            der.push_back(static_cast<std::byte>(size >> (index * types::bits_per_byte)));
        }
    }

    der.insert(der.end(), octets.begin(), octets.end());
    return der;
}

template<std::size_t size>
inline void RsaDer::_append(Data& der, const std::array<std::uint8_t, size>& bytes) {
    std::transform(bytes.begin(), bytes.end(), std::back_inserter(der),
                   [](std::uint8_t byte) { return static_cast<std::byte>(byte); });
}

// Whether the element found is exactly the bytes given.
template<std::size_t size>
inline bool RsaDer::_holds(const Data& der, const DerReader::Element& found,
                           const std::array<std::uint8_t, size>& bytes) {
    if (found.end - found.begin != size) {
        return false;
    }

    for (std::size_t index = 0; index < size; ++index) {
        if (der.at(found.begin + index) != static_cast<std::byte>(bytes.at(index))) {
            return false;
        }
    }

    return true;
}

inline RsaDer::Data RsaDer::_contents(const Data& der, std::size_t start, std::size_t end) {
    return {std::next(der.begin(), static_cast<std::ptrdiff_t>(start)),
            std::next(der.begin(), static_cast<std::ptrdiff_t>(end))};
}

} // namespace crypto
