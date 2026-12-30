#include "Departures.hpp"

#include <mutex>
#include <utility>

#include "Identifier.hpp"
#include "types/Check.hpp"

using std::scoped_lock;
using types::Check;

namespace storage {

Departures::Departure::Departure(Ptr departures, const Identifier& identifier)
    : m_departures(Check::present(std::move(departures), "A departure's departures")) {
    const scoped_lock lock(m_departures->m_mutex);

    m_entry = m_departures->m_departing.insert(identifier.to_string());
}

Departures::Departure::~Departure() {
    const scoped_lock lock(m_departures->m_mutex);

    m_departures->m_departing.erase(m_entry);
}

bool Departures::includes(const Identifier& identifier) const {
    const scoped_lock lock(m_mutex);

    return 0 != m_departing.count(identifier.to_string());
}

} // namespace storage
