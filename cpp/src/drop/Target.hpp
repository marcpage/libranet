#pragma once

#include <cstddef>
#include <string_view>

#include "crypto/IHasher.hpp"
#include "storage/HashPrefix.hpp"

namespace drop {

// Where a drop goes (HttpApi §9.3). Its methods throw std::invalid_argument
// for a hash that is not as long as a SHA-256 one.
class Target {
public:
    using Hash = crypto::IHasher::Data;

    // Throws std::invalid_argument for text that is not UTF-8.
    [[nodiscard]] static Target of(std::string_view text);

    // The whole of the target's hash, for a search to name (§9.4).
    [[nodiscard]] const storage::HashPrefix& prefix() const noexcept;
    // How many leading bits hash shares with the target's.
    [[nodiscard]] std::size_t matching_bits(const Hash& hash) const;
    // Whether left is nearer than right is, by exclusive or with the target's
    // hash. The nearer shares at least as many leading bits with it.
    [[nodiscard]] bool is_nearer(const Hash& left, const Hash& right) const;

private:
    Hash m_hash;
    storage::HashPrefix m_prefix;

    explicit Target(Hash hash);
};

} // namespace drop
