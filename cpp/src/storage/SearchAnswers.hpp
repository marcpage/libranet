#pragma once

#include <chrono>
#include <cstddef>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "HashPrefix.hpp"
#include "Identifier.hpp"
#include "ShunnedContent.hpp"

namespace storage {

// The answers to searches for a prefix of a hash (HttpApi §6), best first,
// from what the node holds and what its peers named. An answer is kept until
// it has gone ttl unchanged. Safe to use from any thread.
// cppcheck-suppress noConstructor
class SearchAnswers {
public:
    using Clock = std::chrono::steady_clock;
    using Milliseconds = std::chrono::milliseconds;
    // In any order. Called from the threads searching, several at once.
    using FindHeld = std::function<std::vector<Identifier>(const HashPrefix&)>;
    using ClockFunction = std::function<Clock::time_point()>;

    // So that what peers name cannot grow an answer without end.
    static constexpr std::size_t default_max_identifiers = 65'536;
    // As the Python node's storage.search_min_bits.
    static constexpr std::size_t default_min_bits = 24;

    // Throws std::invalid_argument for a ttl_ms not more than zero, or a
    // function missing. An answer names no more than max_identifiers, the
    // best, and nothing that is in shunned when it is given (HttpApi §5.5).
    // With no shunned, nothing is left out.
    SearchAnswers(FindHeld find_held, std::size_t min_bits, Milliseconds ttl_ms,
                  ClockFunction clock = &Clock::now,
                  std::size_t max_identifiers = default_max_identifiers,
                  ShunnedContent::Ptr shunned = nullptr);

    // The one kept, or else a new one, of what the node holds.
    [[nodiscard]] std::vector<Identifier> answer(const HashPrefix& prefix);

    // Of what the node holds now, with what the one kept names besides, so
    // that content just stored is found at once (HttpApi §9.7).
    [[nodiscard]] std::vector<Identifier> answer_afresh(const HashPrefix& prefix);

    // Less what does not match prefix, as a peer may hold its answers to fewer
    // bits.
    void add(const HashPrefix& prefix, const std::vector<Identifier>& named);

    ~SearchAnswers() = default;

    SearchAnswers(const SearchAnswers&) = delete;
    SearchAnswers& operator=(const SearchAnswers&) = delete;
    SearchAnswers(SearchAnswers&&) = delete;
    SearchAnswers& operator=(SearchAnswers&&) = delete;

private:
    struct Answer {
        std::vector<Identifier> identifiers; // Best first
        Clock::time_point changed_at;
    };

    FindHeld m_find_held;
    // Mistaken: cppcheck loses the constructors in files `using` the class.
    // cppcheck-suppress uninitMemberVarNoCtor
    std::size_t m_min_bits;
    Milliseconds m_ttl_ms;
    ClockFunction m_clock;
    // Mistaken: cppcheck loses the constructors in files `using` the class.
    // cppcheck-suppress uninitMemberVarNoCtor
    std::size_t m_max_identifiers;
    ShunnedContent::Ptr m_shunned;
    std::mutex m_mutex;
    std::map<std::string, Answer> m_answers; // By prefix; guarded by m_mutex
    Clock::time_point m_last_sweep;          // Guarded by m_mutex

    [[nodiscard]] std::optional<std::vector<Identifier>> _find_kept(const HashPrefix& prefix);
    [[nodiscard]] std::vector<Identifier> _merge(const HashPrefix& prefix,
                                                 std::vector<Identifier> found);
    void _sweep(Clock::time_point now);
};

} // namespace storage
