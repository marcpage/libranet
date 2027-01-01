#include "Identifier.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>

#include "Zlib.hpp"
#include "crypto/IHasher.hpp"
#include "logger/Logger.hpp"
#include "types/Constants.hpp"
#include "types/Converter.hpp"
#include "types/Json.hpp"

using crypto::IHasher;
using std::atomic;
using std::invalid_argument;
using std::nullopt;
using std::optional;
using std::size_t;
using std::string;
using std::string_view;
using std::tie;
using std::uint64_t;
using storage::Identifier;
using types::bits_per_hex_digit;
using types::Converter;
using types::hex_digits_either_case;
using types::hex_digits_per_byte;
using types::Json;

namespace {

// Whether data hashes to identifier. SHA-256 is the only algorithm
// supported, so an identifier made with no algorithm names no data.
bool is_hash_of(const Identifier& identifier, const Identifier::Data& data) {
    return Identifier::of(data) == identifier;
}

// How many hex digits a SHA-256 hash has: two for each byte of its digest.
// Found when first asked, so that a hasher is made only once.
size_t sha256_digits() {
    static const size_t digits = IHasher::Sha256()->digest_size() * hex_digits_per_byte;

    return digits;
}

// Warns of the first algorithm refused, from any thread, since content
// under one the node does not know may mean the node needs updating. Those
// after it are not logged, so that requests for them cannot fill the log.
void warn_unsupported(const string& algorithm) {
    static atomic<bool> warned{false};

    if (!warned.exchange(true)) {
        lWarn << "The node may need updating: it does not know the hash algorithm" << algorithm
              << "(only the first unknown algorithm is logged)";
    }
}

} // namespace

namespace storage {

Identifier Identifier::parse(string_view text) {
    const auto algorithm = algorithm_in(text);

    // Refused here, so that what comes before a slash in text of another form
    // is not warned of as an algorithm the node does not know.
    if (!algorithm) {
        throw invalid_argument("Invalid identifier format: not \"{algorithm}/{hash}\"");
    }

    return Identifier(string(*algorithm), string(text.substr(algorithm->size() + 1)));
}

optional<Identifier> Identifier::try_parse(string_view text) {
    try {
        return parse(text);
    } catch (const invalid_argument& error) {
        // Not an identifier of a supported algorithm: nothing.
        lDebug << "Not an identifier:" << error.what();
        return nullopt;
    }
}

Identifier Identifier::of(const Data& data) {
    return Identifier(string(sha256), IHasher::Sha256()->hex_digest(data));
}

optional<Identifier> Identifier::try_from_json(const Json& value) {
    if (!value.is_string()) {
        return nullopt;
    }

    return try_parse(value.string());
}

Identifier::Identifier(string algorithm, string hash)
    : m_algorithm(std::move(algorithm)), m_hash(std::move(hash)) {
    m_algorithm = Converter::lower_case(m_algorithm);

    if (!is_supported(m_algorithm)) {
        warn_unsupported(m_algorithm);
        throw invalid_argument("Invalid identifier format: unsupported algorithm");
    }

    if (m_hash.size() != sha256_digits()
        || m_hash.find_first_not_of(hex_digits_either_case) != string::npos) {
        throw invalid_argument("Invalid identifier format: hash is not hex digits, as many "
                               "as the algorithm's digest has");
    }

    m_hash = Converter::lower_case(m_hash);
}

const string& Identifier::algorithm() const noexcept {
    return m_algorithm;
}

const string& Identifier::hash() const noexcept {
    return m_hash;
}

string Identifier::to_string() const {
    return m_algorithm + "/" + m_hash;
}

uint64_t Identifier::leading_bits(size_t bits) const {
    const auto digits = (bits + bits_per_hex_digit - 1) / bits_per_hex_digit;

    if (m_hash.size() < digits) {
        throw invalid_argument("An identifier's hash is shorter than "
                               + std::to_string(bits) + " bits");
    }

    const auto leading = string_view(m_hash).substr(0, digits);
    const auto value = Converter::parse_hex(leading);

    return value >> ((digits * bits_per_hex_digit) - bits);
}

optional<Identifier::Data> Identifier::content_of(const Data& body,
                                                  size_t limit) const {
    if (is_hash_of(*this, body)) {
        return body;
    }

    auto content = Zlib::decompress(body, limit);

    if (!content || !is_hash_of(*this, *content)) {
        return nullopt;
    }

    return content;
}

// SHA-256 is the only algorithm supported, so its hash is the longest.
size_t Identifier::longest_hash_digits() {
    return sha256_digits();
}

bool Identifier::is_supported(string_view algorithm) noexcept {
    return Converter::equal_ignoring_case(sha256, algorithm);
}

optional<string_view> Identifier::algorithm_in(string_view text) {
    const auto slash = text.find('/');

    if (0 == slash || string_view::npos == slash || text.rfind('/') != slash) {
        return nullopt;
    }

    return text.substr(0, slash);
}

bool operator==(const Identifier& left, const Identifier& right) noexcept {
    return left.m_algorithm == right.m_algorithm && left.m_hash == right.m_hash;
}

bool operator!=(const Identifier& left, const Identifier& right) noexcept {
    return !(left == right);
}

bool operator<(const Identifier& left, const Identifier& right) noexcept {
    return tie(left.m_algorithm, left.m_hash) < tie(right.m_algorithm, right.m_hash);
}

} // namespace storage
