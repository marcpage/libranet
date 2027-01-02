#include "NonceSearch.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <future>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "Target.hpp"
#include "crypto/IHasher.hpp"

using crypto::IHasher;
using drop::NonceSearch;
using drop::Target;
using std::async;
using std::atomic;
using std::future;
using std::invalid_argument;
using std::launch;
using std::nullopt;
using std::optional;
using std::size_t;
using std::string;
using std::thread;
using std::to_string;
using std::uint64_t;
using std::vector;
using std::chrono::duration_cast;
using std::chrono::steady_clock;

namespace {

// How many counts a thread tries between looks at the clock, so that looking
// costs little beside the hashing, and a search still ends within moments.
constexpr uint64_t tries_per_look = 4096;

// The nearest to a target of the nonces tried after a prefix. The prefix is
// hashed once, and each nonce hashes only itself on top of that.
class Tries {
public:
    // Tries the empty nonce.
    Tries(Target target, const NonceSearch::Bytes& prefix)
        : m_target(std::move(target))
        , m_prefix_hasher(IHasher::Sha256())
        , m_hasher(IHasher::Sha256()) {
        m_prefix_hasher->update(prefix);
        m_hash = _hash_with(m_nonce);
    }

    // Tries tries_per_look counts, from first.
    void try_counts(uint64_t first) {
        for (auto count = first; count < first + tries_per_look; ++count) {
            auto nonce = to_string(count);
            auto hash = _hash_with(nonce);

            if (m_target.is_nearer(hash, m_hash)) {
                m_nonce = std::move(nonce);
                m_hash = std::move(hash);
            }
        }
    }

    [[nodiscard]] bool is_nearer_than(const Tries& other) const {
        return m_target.is_nearer(m_hash, other.m_hash);
    }

    [[nodiscard]] const string& nearest_nonce() const noexcept {
        return m_nonce;
    }

    [[nodiscard]] size_t matching_bits() const {
        return m_target.matching_bits(m_hash);
    }

private:
    Target m_target;
    IHasher::Ptr m_prefix_hasher;
    IHasher::Ptr m_hasher;
    string m_nonce;
    Target::Hash m_hash;

    [[nodiscard]] Target::Hash _hash_with(const string& nonce) {
        m_hasher->copy_from(*m_prefix_hasher);
        m_hasher->update(nonce);
        return m_hasher->digest();
    }
};

// One search, as its threads share it. What it is given must outlive it.
class Search {
public:
    Search(const Target& target, const NonceSearch::Bytes& prefix,
           NonceSearch::Milliseconds search_ms, size_t min_bits, const atomic<bool>& is_stopped)
        : m_target(&target)
        , m_prefix(&prefix)
        , m_search_ms(search_ms)
        , m_min_bits(min_bits)
        , m_is_stopped(&is_stopped) {}

    // The nearest nonce of every thread's, once all have ended. One that
    // throws leaves the others to end as they would have.
    [[nodiscard]] string nearest_nonce() {
        auto nearest = _begin();

        if (_is_over()) {
            return nearest.nearest_nonce();
        }

        // None where the system does not say.
        const auto cores = std::max(thread::hardware_concurrency(), 1U);
        vector<future<Tries>> shares;

        shares.reserve(cores);

        for (auto core = 0U; core < cores; ++core) {
            shares.push_back(async(launch::async, [this] { return _search_share(); }));
        }

        for (auto& share : shares) {
            auto tries = share.get();

            if (tries.is_nearer_than(nearest)) {
                nearest = std::move(tries);
            }
        }

        return nearest.nearest_nonce();
    }

private:
    const Target* m_target;
    const NonceSearch::Bytes* m_prefix;
    NonceSearch::Milliseconds m_search_ms;
    size_t m_min_bits;
    const atomic<bool>* m_is_stopped;
    steady_clock::time_point m_started = steady_clock::now();
    atomic<uint64_t> m_next_count{0};
    atomic<bool> m_has_bits{false};

    // The empty nonce, tried.
    [[nodiscard]] Tries _begin() {
        Tries tries(*m_target, *m_prefix);

        _note_bits(tries);
        return tries;
    }

    // What one thread tries.
    [[nodiscard]] Tries _search_share() {
        auto tries = _begin();

        while (!_is_over()) {
            tries.try_counts(m_next_count.fetch_add(tries_per_look));
            _note_bits(tries);
        }

        return tries;
    }

    void _note_bits(const Tries& tries) {
        if (tries.matching_bits() >= m_min_bits) {
            m_has_bits = true;
        }
    }

    // The time taken is what is compared, as a deadline could overflow.
    [[nodiscard]] bool _is_over() const {
        const auto taken_ms =
            duration_cast<NonceSearch::Milliseconds>(steady_clock::now() - m_started);

        return *m_is_stopped || (m_has_bits && taken_ms >= m_search_ms);
    }
};

void check(const Target& target, NonceSearch::Milliseconds search_ms, size_t min_bits) {
    if (search_ms < NonceSearch::Milliseconds::zero()) {
        throw invalid_argument("A nonce search cannot take less than no time");
    }

    if (min_bits > target.prefix().bits()) {
        throw invalid_argument("A hash has fewer bits than a nonce search must match: "
                               + to_string(min_bits));
    }
}

} // namespace

namespace drop {

optional<string> NonceSearch::find(const Target& target, const Bytes& prefix,
                                   Milliseconds search_ms, size_t min_bits) const {
    check(target, search_ms, min_bits);

    auto nonce = Search(target, prefix, search_ms, min_bits, m_is_stopped).nearest_nonce();

    if (m_is_stopped) {
        return nullopt;
    }

    return nonce;
}

void NonceSearch::stop() noexcept {
    m_is_stopped = true;
}

} // namespace drop
