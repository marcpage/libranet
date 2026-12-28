#pragma once

#include <algorithm>
#include <chrono>
#include <map>
#include <utility>
#include <vector>

namespace types {

// Keys, each held until a time of its own. The caller reads the clock, and
// keeps other threads out.
template<typename Key>
class ExpiringSet {
public:
    using Clock = std::chrono::steady_clock;
    using Milliseconds = std::chrono::milliseconds;

    // Holds key for duration_ms from now, unless it is held longer already,
    // and drops the keys whose time is past.
    void hold(Key key, Clock::time_point now, Milliseconds duration_ms);

    [[nodiscard]] bool is_held(const Key& key, Clock::time_point now) const;

    // In order.
    [[nodiscard]] std::vector<Key> held(Clock::time_point now) const;

private:
    std::map<Key, Clock::time_point> m_held_until;

    void _drop_expired(Clock::time_point now);
};

template<typename Key>
void ExpiringSet<Key>::hold(Key key, Clock::time_point now, Milliseconds duration_ms) {
    const auto until = now + duration_ms;

    _drop_expired(now);

    const auto [entry, added] = m_held_until.try_emplace(std::move(key), until);

    if (!added) {
        entry->second = std::max(entry->second, until);
    }
}

template<typename Key>
bool ExpiringSet<Key>::is_held(const Key& key, Clock::time_point now) const {
    const auto entry = m_held_until.find(key);

    return entry != m_held_until.end() && now < entry->second;
}

template<typename Key>
std::vector<Key> ExpiringSet<Key>::held(Clock::time_point now) const {
    std::vector<Key> keys;

    for (const auto& [key, until] : m_held_until) {
        if (now < until) {
            keys.push_back(key);
        }
    }

    return keys;
}

template<typename Key>
void ExpiringSet<Key>::_drop_expired(Clock::time_point now) {
    for (auto entry = m_held_until.begin(); entry != m_held_until.end();) {
        if (entry->second <= now) {
            entry = m_held_until.erase(entry);
        } else {
            ++entry;
        }
    }
}

} // namespace types
