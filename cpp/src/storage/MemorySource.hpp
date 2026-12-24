#pragma once

#include <cstdint>
#include <map>
#include <numeric>
#include <optional>
#include <string>
#include <utility>

#include "HashPrefix.hpp"
#include "IDataSource.hpp"
#include "Identifier.hpp"

namespace storage {

// Keeps in memory what the node makes as it starts. It is put to before other
// threads have it, and only read after, so nothing guards it.
class MemorySource : public IDataSource {
public:
    [[nodiscard]] bool has(const Identifier& identifier) const override;
    [[nodiscard]] std::optional<Data> get(const Identifier& identifier) const override;
    void put(const Identifier& identifier, const Data& body) const override;
    [[nodiscard]] bool remove(const Identifier& identifier) const override;
    [[nodiscard]] std::uintmax_t size() const override;
    [[nodiscard]] Identifiers starting_with(const HashPrefix& prefix) const override;

    MemorySource() = default;
    ~MemorySource() override = default;

    MemorySource(const MemorySource&) = delete;
    MemorySource& operator=(const MemorySource&) = delete;
    MemorySource(MemorySource&&) = delete;
    MemorySource& operator=(MemorySource&&) = delete;

private:
    // By identifier. Mutable, as put() and remove() are const in IDataSource.
    mutable std::map<std::string, Data> m_bodies;
};

inline bool MemorySource::has(const Identifier& identifier) const {
    return m_bodies.find(identifier.to_string()) != m_bodies.end();
}

inline std::optional<IDataSource::Data> MemorySource::get(const Identifier& identifier) const {
    const auto found = m_bodies.find(identifier.to_string());

    if (found == m_bodies.end()) {
        return std::nullopt;
    }

    return found->second;
}

inline void MemorySource::put(const Identifier& identifier, const Data& body) const {
    m_bodies.insert_or_assign(identifier.to_string(), body);
}

inline bool MemorySource::remove(const Identifier& identifier) const {
    return m_bodies.erase(identifier.to_string()) > 0;
}

inline std::uintmax_t MemorySource::size() const {
    return std::accumulate(m_bodies.begin(), m_bodies.end(), std::uintmax_t{0},
                           [](std::uintmax_t total, const auto& held) {
        return total + held.second.size();
    });
}

inline IDataSource::Identifiers MemorySource::starting_with(const HashPrefix& prefix) const {
    Identifiers found;

    for (const auto& [name, body] : m_bodies) {
        auto identifier = Identifier::parse(name);

        if (prefix.matching_bits(identifier) >= prefix.bits()) {
            found.push_back(std::move(identifier));
        }
    }

    return found;
}

} // namespace storage
