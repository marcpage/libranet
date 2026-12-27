#pragma once

#include <array>
#include <optional>
#include <string>
#include <string_view>

#include "crypto/IHasher.hpp"
#include "http/StructuredField.hpp"

namespace identity {

// A Content-Digest field (RFC 9530 §2, HttpApi §11.2).
class ContentDigest {
public:
    // Its sha-256.
    [[nodiscard]] static ContentDigest of(std::string_view body);
    // Throws std::invalid_argument for text that is not a dictionary, names no
    // algorithm known here, or gives a digest that is not a byte sequence.
    [[nodiscard]] static ContentDigest parse(std::string_view text);

    // Whether each digest of an algorithm known here is that of body.
    [[nodiscard]] bool matches(std::string_view body) const;
    // As RFC 9651 §4.1.2 writes a dictionary.
    [[nodiscard]] std::string to_string() const;

private:
    using Bytes = http::StructuredField::Bytes;
    using MakeHasher = crypto::IHasher::Ptr (*)();

    // By its key in RFC 9530's Hash Algorithms for HTTP Digest Fields
    // registry.
    struct Algorithm {
        std::string_view key;
        MakeHasher make_hasher = nullptr;
    };

    // The one a node sends first (HttpApi §11.2).
    static constexpr std::array<Algorithm, 1> known_algorithms{
        Algorithm{"sha-256", &crypto::IHasher::Sha256},
    };

    http::StructuredField m_digests;

    explicit ContentDigest(http::StructuredField digests);

    [[nodiscard]] std::optional<Bytes> _digest(const Algorithm& algorithm) const;
    [[nodiscard]] static Bytes _hash(const Algorithm& algorithm, std::string_view body);
};

} // namespace identity
