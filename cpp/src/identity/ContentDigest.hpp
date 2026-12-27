#pragma once

#include <string>
#include <string_view>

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
    http::StructuredField m_digests;

    explicit ContentDigest(http::StructuredField digests);
};

} // namespace identity
