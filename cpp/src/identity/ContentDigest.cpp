#include "ContentDigest.hpp"

#include <algorithm>
#include <array>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

#include "crypto/IHasher.hpp"
#include "http/StructuredField.hpp"

using crypto::IHasher;
using http::StructuredField;
using std::all_of;
using std::array;
using std::get_if;
using std::invalid_argument;
using std::none_of;
using std::nullopt;
using std::optional;
using std::string;
using std::string_view;

namespace {

using Bytes = StructuredField::Bytes;

using MakeHasher = IHasher::Ptr (*)();

// By its key in RFC 9530's Hash Algorithms for HTTP Digest Fields
// registry.
struct Algorithm {
    string_view key;
    MakeHasher make_hasher = nullptr;
};

// The one a node sends first (HttpApi §11.2).
constexpr array<Algorithm, 1> known_algorithms{
    Algorithm{"sha-256", &IHasher::Sha256},
};

// The digest digests give under algorithm's key, if there is one. Throws
// std::invalid_argument for a key that names other than a byte sequence.
optional<Bytes> digest_in(const StructuredField& digests,
                          const Algorithm& algorithm) {
    const auto member = digests.member(algorithm.key);

    if (!member) {
        return nullopt;
    }

    const auto* const item = get_if<StructuredField::Item>(&*member);
    const auto* const digest = nullptr == item ? nullptr : get_if<Bytes>(&item->value);

    if (nullptr == digest) {
        throw invalid_argument("A Content-Digest gives a " + string(algorithm.key)
                               + " digest as a byte sequence");
    }

    return *digest;
}

Bytes hash_of(const Algorithm& algorithm, string_view body) {
    const auto hasher = algorithm.make_hasher();

    hasher->update(body);
    return hasher->digest();
}

} // namespace

namespace identity {

ContentDigest ContentDigest::of(string_view body) {
    const auto& algorithm = known_algorithms.front();
    StructuredField::Item digest{hash_of(algorithm, body), {}};
    StructuredField digests;

    digests.set(string(algorithm.key), std::move(digest));
    return ContentDigest(std::move(digests));
}

ContentDigest ContentDigest::parse(string_view text) {
    return ContentDigest(StructuredField::parse(text));
}

bool ContentDigest::matches(string_view body) const {
    const auto is_of_body = [this, body](const Algorithm& algorithm) {
        const auto digest = digest_in(m_digests, algorithm);

        return !digest || hash_of(algorithm, body) == *digest;
    };

    return all_of(known_algorithms.begin(), known_algorithms.end(), is_of_body);
}

string ContentDigest::to_string() const {
    return m_digests.to_string();
}

// Throws std::invalid_argument for digests that name no algorithm known
// here, or that give a digest of one as other than a byte sequence.
ContentDigest::ContentDigest(StructuredField digests)
    : m_digests(std::move(digests)) {
    if (none_of(known_algorithms.begin(), known_algorithms.end(),
                [this](const Algorithm& algorithm) {
        return digest_in(m_digests, algorithm).has_value();
    })) {
        throw invalid_argument("A Content-Digest names no algorithm known here: "
                               + m_digests.to_string());
    }
}

} // namespace identity
