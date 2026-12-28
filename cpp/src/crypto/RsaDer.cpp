#include "RsaDer.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <stdexcept>
#include <vector>

#include "DerReader.hpp"
#include "types/Constants.hpp"

using crypto::DerReader;
using crypto::RsaDer;
using std::array;
using std::back_inserter;
using std::invalid_argument;
using std::next;
using std::ptrdiff_t;
using std::size_t;
using std::transform;
using std::uint8_t;
using types::bits_per_byte;

namespace {

using Data = RsaDer::Data;

// NULL, the parameters of rsaEncryption, as RFC 3279 requires.
constexpr array<uint8_t, 2> null_parameters{0x05, 0x00};
// PKCS #8's version: the INTEGER 0.
constexpr array<uint8_t, 3> pkcs8_version{0x02, 0x01, 0x00};

template<size_t size>
void append(Data& der, const array<uint8_t, size>& bytes) {
    transform(bytes.begin(), bytes.end(), back_inserter(der),
              [](uint8_t byte) { return static_cast<std::byte>(byte); });
}

// The DER element of tag around octets, its contents, with its length as short
// as it can be.
Data element_of(std::byte tag, const Data& octets) {
    Data der{tag};
    const auto size = octets.size();

    if (size < DerReader::long_length) {
        der.push_back(static_cast<std::byte>(size));
    } else {
        size_t length_bytes = 0;

        for (auto rest = size; rest > 0; rest >>= bits_per_byte) {
            ++length_bytes;
        }

        der.push_back(static_cast<std::byte>(DerReader::long_length | length_bytes));

        for (auto index = length_bytes; index-- > 0;) {
            der.push_back(static_cast<std::byte>(size >> (index * bits_per_byte)));
        }
    }

    der.insert(der.end(), octets.begin(), octets.end());
    return der;
}

// The AlgorithmIdentifier of an RSA key.
Data rsa_algorithm() {
    Data identifier;

    append(identifier, RsaDer::rsa_encryption);

    auto algorithm = element_of(DerReader::object_identifier_tag, identifier);

    append(algorithm, null_parameters);
    return element_of(DerReader::sequence_tag, algorithm);
}

// Whether the element found is exactly the bytes given.
template<size_t size>
bool holds(const Data& der, const DerReader::Element& found, const array<uint8_t, size>& bytes) {
    if (found.end - found.begin != size) {
        return false;
    }

    for (size_t index = 0; index < size; ++index) {
        if (der.at(found.begin + index) != static_cast<std::byte>(bytes.at(index))) {
            return false;
        }
    }

    return true;
}

Data contents_of(const Data& der, size_t start, size_t end) {
    return {next(der.begin(), static_cast<ptrdiff_t>(start)),
            next(der.begin(), static_cast<ptrdiff_t>(end))};
}

} // namespace

namespace crypto {

RsaDer::Data RsaDer::spki_from_pkcs1(const Data& pkcs1) {
    Data bits{std::byte{0x00}}; // No bits of the last byte go unused.
    auto info = rsa_algorithm();

    bits.insert(bits.end(), pkcs1.begin(), pkcs1.end());

    const auto bit_string = element_of(DerReader::bit_string_tag, bits);

    info.insert(info.end(), bit_string.begin(), bit_string.end());
    return element_of(DerReader::sequence_tag, info);
}

RsaDer::Data RsaDer::pkcs8_from_pkcs1(const Data& pkcs1) {
    const auto algorithm = rsa_algorithm();
    Data info;

    append(info, pkcs8_version);
    info.insert(info.end(), algorithm.begin(), algorithm.end());

    const auto octet_string = element_of(DerReader::octet_string_tag, pkcs1);

    info.insert(info.end(), octet_string.begin(), octet_string.end());
    return element_of(DerReader::sequence_tag, info);
}

RsaDer::Data RsaDer::pkcs1_from_spki(const Data& spki) {
    size_t offset = 0;
    const auto info = DerReader::read(spki, offset, spki.size(), DerReader::sequence_tag);

    if (offset != spki.size()) {
        throw invalid_argument("Bytes after the SubjectPublicKeyInfo");
    }

    offset = info.contents_start;

    const auto algorithm = DerReader::read(spki, offset, info.end, DerReader::sequence_tag);
    const auto bits = DerReader::read(spki, offset, info.end, DerReader::bit_string_tag);

    if (contents_of(spki, algorithm.begin, algorithm.end) != rsa_algorithm()) {
        throw invalid_argument("Not an RSA public key");
    }

    if (offset != info.end || bits.contents_start == bits.end
        || spki.at(bits.contents_start) != std::byte{0x00}) {
        throw invalid_argument("Not a SubjectPublicKeyInfo public key");
    }

    return contents_of(spki, bits.contents_start + 1, bits.end);
}

RsaDer::Data RsaDer::pkcs1_from_pkcs8(const Data& pkcs8) {
    size_t offset = 0;
    const auto info = DerReader::read(pkcs8, offset, pkcs8.size(), DerReader::sequence_tag);

    if (offset != pkcs8.size()) {
        throw invalid_argument("Bytes after the PKCS #8 private key");
    }

    offset = info.contents_start;

    const auto version = DerReader::read(pkcs8, offset, info.end, DerReader::integer_tag);
    const auto algorithm = DerReader::read(pkcs8, offset, info.end, DerReader::sequence_tag);
    const auto key = DerReader::read(pkcs8, offset, info.end, DerReader::octet_string_tag);

    if (contents_of(pkcs8, algorithm.begin, algorithm.end) != rsa_algorithm()) {
        throw invalid_argument("Not an RSA private key");
    }

    // Attributes, after the key, are refused: nothing here writes them.
    if (!holds(pkcs8, version, pkcs8_version)
        || offset != info.end) {
        throw invalid_argument("Not a PKCS #8 private key");
    }

    return contents_of(pkcs8, key.contents_start, key.end);
}

} // namespace crypto
