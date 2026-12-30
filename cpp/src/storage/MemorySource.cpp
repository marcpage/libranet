#include "MemorySource.hpp"

#include <cstdint>
#include <map>
#include <numeric>
#include <optional>
#include <utility>
#include <vector>

#include "HashPrefix.hpp"
#include "IDataSource.hpp"
#include "Identifier.hpp"

using std::accumulate;
using std::nullopt;
using std::optional;
using std::uintmax_t;
using std::vector;

namespace storage {

bool MemorySource::has(const Identifier& identifier) const {
    return m_bodies.find(identifier.to_string()) != m_bodies.end();
}

optional<IDataSource::Data> MemorySource::get(const Identifier& identifier) const {
    const auto found = m_bodies.find(identifier.to_string());

    if (found == m_bodies.end()) {
        return nullopt;
    }

    return found->second;
}

void MemorySource::put(const Identifier& identifier, const Data& body) const {
    m_bodies.insert_or_assign(identifier.to_string(), body);
}

bool MemorySource::remove(const Identifier& identifier) const {
    return m_bodies.erase(identifier.to_string()) > 0;
}

uintmax_t MemorySource::size() const {
    return accumulate(m_bodies.begin(), m_bodies.end(), uintmax_t{0},
                      [](uintmax_t total, const auto& held) {
        return total + held.second.size();
    });
}

vector<IDataSource::Held> MemorySource::held() const {
    vector<Held> found;

    found.reserve(m_bodies.size());

    for (const auto& [name, body] : m_bodies) {
        found.push_back({Identifier::parse(name), body.size()});
    }

    return found;
}

IDataSource::Identifiers MemorySource::starting_with(const HashPrefix& prefix) const {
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
