#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include "storage/Identifier.hpp"

namespace bundle {

// A part stored encrypted, named with its key, as
// "{algorithm}/{hash}/AES256-CBC[-IV:{hex}]/{key}" (BundleSpecification §7).
// No error shows the key, which is what keeps the part unread.
class PartPath {
public:
    using Data = std::vector<std::byte>;

    // What comes before an IV named after a cipher (BundleSpecification §6.1,
    // §7.1).
    static constexpr std::string_view initialization_vector_prefix = "-IV:";

    struct Encrypted;

    // content under its own SHA-256, compressed first when that is smaller, so
    // that the same content always has the same path (BundleSpecification
    // §7.2, §7.3). The ciphertext is up to an AES block longer than content.
    [[nodiscard]] static Encrypted encrypt(const Data& content);

    // Throws std::invalid_argument, saying why, for text that is not one, as
    // a part named without a key is not.
    [[nodiscard]] static PartPath parse(std::string_view text);
    // Whether segment, the third of a path, names a cipher the node reads,
    // whatever IV it names.
    [[nodiscard]] static bool is_cipher(std::string_view segment);

    // Of the ciphertext, not of what it holds.
    [[nodiscard]] const storage::Identifier& identifier() const noexcept;
    // Its hex in lower case, and with no IV when that is all zeros.
    [[nodiscard]] std::string to_string() const;
    // What the part holds, given the ciphertext identifier() names. Throws
    // std::invalid_argument when ciphertext does not decrypt to what the key
    // is the SHA-256 of, or to a zlib stream of it, or when that stream holds
    // more than limit bytes.
    [[nodiscard]] Data open(const Data& ciphertext, std::size_t limit) const;

    // text, such as a request's target, with "<key>" in place of the key of
    // each path in it, for a log to show. A key is left out even where the
    // rest of its path is not valid, or its cipher is in another case.
    [[nodiscard]] static std::string without_keys(std::string_view text);

private:
    storage::Identifier m_identifier;
    Data m_initialization_vector;
    Data m_key;

    PartPath(storage::Identifier identifier, Data initialization_vector, Data key);
};

// What to store under the identifier of path.
struct PartPath::Encrypted {
    PartPath path;
    Data ciphertext;
};

} // namespace bundle
