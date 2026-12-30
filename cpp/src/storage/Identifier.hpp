#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "types/Json.hpp"

namespace storage {

class Identifier {
public:
    // HttpApi §5.4 refuses any other. The algorithm names a directory in a
    // store, so a name not on this list, such as "..", must never reach a
    // path.
    static constexpr std::string_view sha256 = "sha256";

    using Data = std::vector<std::byte>;

    // The identifier text names, as "{algorithm}/{hash}" and nothing more.
    // Throws std::invalid_argument, saying why, for text that is not one of a
    // supported algorithm, which is warned of as the constructor warns of it.
    [[nodiscard]] static Identifier parse(std::string_view text);
    [[nodiscard]] static std::optional<Identifier> try_parse(std::string_view text);
    [[nodiscard]] static Identifier of(const Data& data);
    // Nothing for a value that is not a string try_parse() reads.
    [[nodiscard]] static std::optional<Identifier> try_from_json(const types::Json& value);

    // Throws std::invalid_argument for an algorithm that is not supported, or
    // a hash that is not its digest's hex digits. Both are taken in any case,
    // and kept in lower case (HttpApi §5.4).
    Identifier(std::string algorithm, std::string hash);

    [[nodiscard]] const std::string& algorithm() const noexcept;
    [[nodiscard]] const std::string& hash() const noexcept;
    [[nodiscard]] std::string to_string() const;
    // The value of the hash's first bits bits, 1 to 64 of them. Throws
    // std::invalid_argument for a hash shorter than that, as an identifier
    // made with no hash has.
    [[nodiscard]] std::uint64_t leading_bits(std::size_t bits) const;
    // body itself, when it hashes to this identifier, or what it decompresses
    // to, when that does (HighLevelDesign §4.1.1, HttpApi §8). Nothing when it
    // is neither, or decompresses to more than limit bytes. Throws
    // std::bad_alloc if zlib runs out of memory.
    [[nodiscard]] std::optional<Data> content_of(const Data& body, std::size_t limit) const;
    [[nodiscard]] static std::size_t longest_hash_digits();
    // So that an identifier under an unknown algorithm can be told from one
    // that is not valid. The algorithm may be in any case.
    [[nodiscard]] static bool is_supported(std::string_view algorithm) noexcept;
    // The algorithm text names, supported or not, or nothing when text is not
    // "{algorithm}/{hash}". Its hash is not checked, but for having no slash.
    [[nodiscard]] static std::optional<std::string_view> algorithm_in(std::string_view text);

    // By algorithm, then hash.
    friend bool operator==(const Identifier& left, const Identifier& right) noexcept;
    friend bool operator!=(const Identifier& left, const Identifier& right) noexcept;
    friend bool operator<(const Identifier& left, const Identifier& right) noexcept;

    Identifier() = default;

private:
    std::string m_algorithm;
    std::string m_hash;
};

} // namespace storage
