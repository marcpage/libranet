#pragma once

#include <atomic>
#include <chrono>
#include <cstddef>
#include <optional>
#include <string>

#include "Target.hpp"
#include "crypto/IHasher.hpp"

namespace drop {

// Searches for the nonce that puts a drop nearest its target (HttpApi §9.2),
// on a thread for each core.
class NonceSearch {
public:
    using Bytes = crypto::IHasher::Data;
    using Milliseconds = std::chrono::milliseconds;

    NonceSearch() = default;

    // The nonce, of those tried, that hashes nearest target when it follows
    // prefix, which is a drop's content and its null byte. They are tried for
    // all of search_ms, and after that until one shares min_bits leading bits
    // with target. None once stopped. Throws std::invalid_argument for a
    // negative search_ms, or more bits than target has.
    [[nodiscard]] std::optional<std::string> find(const Target& target, const Bytes& prefix,
                                                  Milliseconds search_ms,
                                                  std::size_t min_bits) const;
    // Ends each search, and each begun after. Any thread may call it.
    void stop() noexcept;

    ~NonceSearch() = default;

    NonceSearch(const NonceSearch&) = delete;
    NonceSearch& operator=(const NonceSearch&) = delete;
    NonceSearch(NonceSearch&&) = delete;
    NonceSearch& operator=(NonceSearch&&) = delete;

private:
    std::atomic<bool> m_is_stopped{false};
};

} // namespace drop
