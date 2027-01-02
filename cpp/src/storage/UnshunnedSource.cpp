#include "UnshunnedSource.hpp"

#include <algorithm>
#include <cstdint>
#include <numeric>
#include <optional>
#include <utility>
#include <vector>

#include "HashPrefix.hpp"
#include "IDataSource.hpp"
#include "Identifier.hpp"
#include "ShunnedContent.hpp"
#include "types/Check.hpp"

using std::accumulate;
using std::nullopt;
using std::optional;
using std::remove_if;
using std::uintmax_t;
using std::vector;
using types::Check;

namespace storage {

UnshunnedSource::UnshunnedSource(IDataSource::Ptr store, ShunnedContent::Ptr shunned)
    : m_store(Check::present(std::move(store), "An unshunned source's store"))
    , m_shunned(Check::present(std::move(shunned), "An unshunned source's list")) {}

bool UnshunnedSource::has(const Identifier& identifier) const {
    return !m_shunned->includes(identifier) && m_store->has(identifier);
}

optional<IDataSource::Data> UnshunnedSource::get(const Identifier& identifier) const {
    if (m_shunned->includes(identifier)) {
        return nullopt;
    }

    return m_store->get(identifier);
}

void UnshunnedSource::put(const Identifier& identifier, const Data& body) const {
    if (!m_shunned->includes(identifier)) {
        m_store->put(identifier, body);
    }
}

bool UnshunnedSource::remove(const Identifier& identifier) const {
    return !m_shunned->includes(identifier) && m_store->remove(identifier);
}

uintmax_t UnshunnedSource::size() const {
    const auto objects = held();

    return accumulate(objects.begin(), objects.end(), uintmax_t{0},
                      [](uintmax_t total, const Held& object) { return total + object.size; });
}

vector<IDataSource::Held> UnshunnedSource::held() const {
    auto objects = m_store->held();
    const auto is_shunned = [this](const Held& object) {
        return m_shunned->includes(object.identifier);
    };

    objects.erase(remove_if(objects.begin(), objects.end(), is_shunned), objects.end());
    return objects;
}

IDataSource::Identifiers UnshunnedSource::starting_with(const HashPrefix& prefix) const {
    auto found = m_store->starting_with(prefix);
    const auto is_shunned = [this](const Identifier& identifier) {
        return m_shunned->includes(identifier);
    };

    found.erase(remove_if(found.begin(), found.end(), is_shunned), found.end());
    return found;
}

} // namespace storage
