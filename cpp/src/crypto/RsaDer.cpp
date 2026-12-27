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

using std::array;
using std::back_inserter;
using std::invalid_argument;
using std::next;
using std::ptrdiff_t;
using std::size_t;
using std::transform;
using std::uint8_t;
using types::bits_per_byte;

namespace crypto {

RsaDer::Data RsaDer::spki_from_pkcs1(const Data& pkcs1) {
    Data bits{std::byte{0x00}}; // No bits of the last byte go unused.
    auto info = _rsa_algorithm();

    bits.insert(bits.end(), pkcs1.begin(), pkcs1.end());

    const auto bit_string = _element(DerReader::bit_string_tag, bits);

    info.insert(info.end(), bit_string.begin(), bit_string.end());
    return _element(DerReader::sequence_tag, info);
}

RsaDer::Data RsaDer::pkcs8_from_pkcs1(const Data& pkcs1) {
    const auto algorithm = _rsa_algorithm();
    Data info;

    _append(info, pkcs8_version);
    info.insert(info.end(), algorithm.begin(), algorithm.end());

    const auto octet_string = _element(DerReader::octet_string_tag, pkcs1);

    info.insert(info.end(), octet_string.begin(), octet_string.end());
    return _element(DerReader::sequence_tag, info);
}

RsaDer::Data RsaDer::pkcs1_from_spki(const Data& spki) {
    size_t offset = 0;
    const auto info = DerReader::read(spki, offset, spki.size(), DerReader::sequence_tag);

    if (offset != spki.size()) {
        throw invalid_argument("Bytes after the SubjectPublicKeyInfo");
    }

    offset = info.start;

    const auto algorithm = DerReader::read(spki, offset, info.end, DerReader::sequence_tag);
    const auto bits = DerReader::read(spki, offset, info.end, DerReader::bit_string_tag);

    if (_contents(spki, algorithm.begin, algorithm.end) != _rsa_algorithm()) {
        throw invalid_argument("Not an RSA public key");
    }

    if (offset != info.end || bits.start == bits.end || spki.at(bits.start) != std::byte{0x00}) {
        throw invalid_argument("Not a SubjectPublicKeyInfo public key");
    }

    return _contents(spki, bits.start + 1, bits.end);
}

RsaDer::Data RsaDer::pkcs1_from_pkcs8(const Data& pkcs8) {
    size_t offset = 0;
    const auto info = DerReader::read(pkcs8, offset, pkcs8.size(), DerReader::sequence_tag);

    if (offset != pkcs8.size()) {
        throw invalid_argument("Bytes after the PKCS #8 private key");
    }

    offset = info.start;

    const auto version = DerReader::read(pkcs8, offset, info.end, DerReader::integer_tag);
    const auto algorithm = DerReader::read(pkcs8, offset, info.end, DerReader::sequence_tag);
    const auto key = DerReader::read(pkcs8, offset, info.end, DerReader::octet_string_tag);

    if (_contents(pkcs8, algorithm.begin, algorithm.end) != _rsa_algorithm()) {
        throw invalid_argument("Not an RSA private key");
    }

    // Attributes, after the key, are refused: nothing here writes them.
    if (!_holds(pkcs8, version, pkcs8_version)
        || offset != info.end) {
        throw invalid_argument("Not a PKCS #8 private key");
    }

    return _contents(pkcs8, key.start, key.end);
}

// The AlgorithmIdentifier of an RSA key.
RsaDer::Data RsaDer::_rsa_algorithm() {
    Data identifier;

    _append(identifier, rsa_encryption);

    auto algorithm = _element(DerReader::object_identifier_tag, identifier);

    _append(algorithm, null_parameters);
    return _element(DerReader::sequence_tag, algorithm);
}

// The DER element of tag around octets, its contents, with its length as short
// as it can be.
RsaDer::Data RsaDer::_element(std::byte tag, const Data& octets) {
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

template<size_t size>
void RsaDer::_append(Data& der, const array<uint8_t, size>& bytes) {
    transform(bytes.begin(), bytes.end(), back_inserter(der),
              [](uint8_t byte) { return static_cast<std::byte>(byte); });
}

// Whether the element found is exactly the bytes given.
template<size_t size>
bool RsaDer::_holds(const Data& der, const DerReader::Element& found,
                    const array<uint8_t, size>& bytes) {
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

RsaDer::Data RsaDer::_contents(const Data& der, size_t start, size_t end) {
    return {next(der.begin(), static_cast<ptrdiff_t>(start)),
            next(der.begin(), static_cast<ptrdiff_t>(end))};
}

} // namespace crypto
