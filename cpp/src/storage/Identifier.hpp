#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include "crypto/IHasher.hpp"
#include "logger/Logger.hpp"
#include "storage/Zlib.hpp"
#include "types/Constants.hpp"
#include "types/Converter.hpp"
#include "types/Json.hpp"

namespace storage {

class Identifier {
public:
    using Data = std::vector<std::byte>;

    // The identifier text names, as "{algorithm}/{hash}" and nothing more.
    // Throws std::invalid_argument, saying why, for text that is not one of a
    // supported algorithm, which is warned of as the constructor warns of it.
    [[nodiscard]] static Identifier parse(std::string_view text);
    // Nothing for text that parse() refuses.
    [[nodiscard]] static std::optional<Identifier> from_text(std::string_view text);
    [[nodiscard]] static Identifier of(const Data& data);
    // Nothing for a value that is not a string from_text() reads.
    [[nodiscard]] static std::optional<Identifier> from_json(const types::Json& value);

    // Throws std::invalid_argument for an algorithm that is not supported, or
    // a hash that is not its digest's hex digits. The hash is kept in lower
    // case (HttpApi §5.4).
    Identifier(std::string algorithm, std::string hash);

    [[nodiscard]] const std::string& algorithm() const noexcept;
    [[nodiscard]] const std::string& hash() const noexcept;
    [[nodiscard]] std::string to_string() const;
    // The value of the hash's first bits bits, 1 to 64 of them. Throws
    // std::invalid_argument for a hash shorter than that, as an identifier made
    // with no hash has.
    [[nodiscard]] std::uint64_t leading_bits(std::size_t bits) const;
    // body itself, when it hashes to this identifier, or what it decompresses
    // to, when that does (HighLevelDesign §4.1.1, HttpApi §8). Nothing when it
    // is neither, or decompresses to more than limit bytes. Throws
    // std::bad_alloc if zlib runs out of memory.
    [[nodiscard]] std::optional<Data> content_of(const Data& body, std::size_t limit) const;
    [[nodiscard]] static std::size_t longest_hash_digits();
    // So that an identifier under an unknown algorithm can be told from one
    // that is not valid.
    [[nodiscard]] static bool is_supported(std::string_view algorithm) noexcept;
    // The algorithm text names, supported or not, or nothing when text is not
    // "{algorithm}/{hash}". Its hash is not checked, but for having no slash.
    [[nodiscard]] static std::optional<std::string_view> algorithm_in(std::string_view text);

    Identifier() = default;

    // By algorithm, then hash.
    friend bool operator==(const Identifier& left, const Identifier& right) noexcept;
    friend bool operator!=(const Identifier& left, const Identifier& right) noexcept;
    friend bool operator<(const Identifier& left, const Identifier& right) noexcept;

private:
    // HttpApi §5.4 refuses any other. The algorithm names a directory in a
    // store, so a name not on this list, such as "..", must never reach a
    // path.
    static constexpr std::string_view sha256 = "sha256";

    std::string m_algorithm;
    std::string m_hash;

    [[nodiscard]] bool _is_hash_of(const Data& data) const;
    [[nodiscard]] static std::size_t _sha256_digits();
    static void _warn_unsupported(const std::string& algorithm);
};

inline Identifier Identifier::parse(std::string_view text) {
    const auto algorithm = algorithm_in(text);

    // Refused here, so that what comes before a slash in text of another form
    // is not warned of as an algorithm the node does not know.
    if (!algorithm) {
        throw std::invalid_argument("Invalid identifier format: not \"{algorithm}/{hash}\"");
    }

    return Identifier(std::string(*algorithm), std::string(text.substr(algorithm->size() + 1)));
}

inline std::optional<Identifier> Identifier::from_text(std::string_view text) {
    try {
        return parse(text);
    } catch (const std::invalid_argument&) {
        // Not an identifier of a supported algorithm: nothing.
        return std::nullopt;
    }
}

inline Identifier Identifier::of(const Data& data) {
    return Identifier(std::string(sha256), crypto::IHasher::Sha256()->hex_digest(data));
}

inline std::optional<Identifier> Identifier::from_json(const types::Json& value) {
    if (!value.is_string()) {
        return std::nullopt;
    }

    return from_text(value.string());
}

inline Identifier::Identifier(std::string algorithm, std::string hash)
    : m_algorithm(std::move(algorithm)), m_hash(std::move(hash)) {
    if (!is_supported(m_algorithm)) {
        _warn_unsupported(m_algorithm);
        throw std::invalid_argument("Invalid identifier format: unsupported algorithm");
    }

    if (m_hash.size() != _sha256_digits()
        || m_hash.find_first_not_of(types::hex_digits_either_case) != std::string::npos) {
        throw std::invalid_argument("Invalid identifier format: hash is not hex digits, as many "
                                    "as the algorithm's digest has");
    }

    m_hash = types::Converter::lower_case(m_hash);
}

inline const std::string& Identifier::algorithm() const noexcept {
    return m_algorithm;
}

inline const std::string& Identifier::hash() const noexcept {
    return m_hash;
}

inline std::string Identifier::to_string() const {
    return m_algorithm + "/" + m_hash;
}

inline std::uint64_t Identifier::leading_bits(std::size_t bits) const {
    const auto digits = (bits + types::bits_per_hex_digit - 1) / types::bits_per_hex_digit;

    if (m_hash.size() < digits) {
        throw std::invalid_argument("An identifier's hash is shorter than "
                                    + std::to_string(bits) + " bits");
    }

    const auto leading = std::string_view(m_hash).substr(0, digits);
    const auto value = types::Converter::parse_hex(leading);

    return value >> ((digits * types::bits_per_hex_digit) - bits);
}

inline std::optional<Identifier::Data> Identifier::content_of(const Data& body,
                                                              std::size_t limit) const {
    if (_is_hash_of(body)) {
        return body;
    }

    auto content = Zlib::decompress(body, limit);

    if (!content || !_is_hash_of(*content)) {
        return std::nullopt;
    }

    return content;
}

// SHA-256 is the only algorithm supported, so its hash is the longest.
inline std::size_t Identifier::longest_hash_digits() {
    return _sha256_digits();
}

inline bool Identifier::is_supported(std::string_view algorithm) noexcept {
    return sha256 == algorithm;
}

inline std::optional<std::string_view> Identifier::algorithm_in(std::string_view text) {
    const auto slash = text.find('/');

    if (0 == slash || std::string_view::npos == slash || text.rfind('/') != slash) {
        return std::nullopt;
    }

    return text.substr(0, slash);
}

inline bool operator==(const Identifier& left, const Identifier& right) noexcept {
    return left.m_algorithm == right.m_algorithm && left.m_hash == right.m_hash;
}

inline bool operator!=(const Identifier& left, const Identifier& right) noexcept {
    return !(left == right);
}

inline bool operator<(const Identifier& left, const Identifier& right) noexcept {
    return std::tie(left.m_algorithm, left.m_hash) < std::tie(right.m_algorithm, right.m_hash);
}

// Whether data hashes to this identifier. SHA-256 is the only algorithm
// supported, so an identifier made with no algorithm names no data.
inline bool Identifier::_is_hash_of(const Data& data) const {
    return of(data) == *this;
}

// How many hex digits a SHA-256 hash has: two for each byte of its digest.
// Found when first asked, so that a hasher is made only once.
inline std::size_t Identifier::_sha256_digits() {
    constexpr std::size_t digits_per_byte = 2;
    static const std::size_t digits = crypto::IHasher::Sha256()->digest_size() * digits_per_byte;

    return digits;
}

// Warns of the first algorithm refused, from any thread, since content
// under one the node does not know may mean the node needs updating. Those
// after it are not logged, so that requests for them cannot fill the log.
inline void Identifier::_warn_unsupported(const std::string& algorithm) {
    static std::atomic<bool> warned{false};

    if (!warned.exchange(true)) {
        lWarn << "The node may need updating: it does not know the hash algorithm" << algorithm
              << "(only the first unknown algorithm is logged)";
    }
}

} // namespace storage
