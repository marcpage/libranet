#include "AnnouncingStore.hpp"

#include <cstdint>
#include <optional>
#include <stdexcept>
#include <utility>
#include <vector>

#include "DataStored.hpp"
#include "HashPrefix.hpp"
#include "IDataSource.hpp"
#include "Identifier.hpp"
#include "StorageGate.hpp"
#include "msg/Channel.hpp"
#include "types/Check.hpp"

using msg::Channel;
using std::optional;
using std::runtime_error;
using std::uintmax_t;
using std::vector;
using types::Check;

namespace storage {

AnnouncingStore::AnnouncingStore(IDataSource::Ptr store, Identifier own_id,
                                 StorageGate& storage_gate)
    : m_store(Check::present(std::move(store), "An announcing store's store"))
    , m_own_id(std::move(own_id))
    , m_storage_gate(&storage_gate) {}

AnnouncingStore::AnnouncingStore(IDataSource::Ptr store, Identifier own_id)
    : m_store(Check::present(std::move(store), "An announcing store's store"))
    , m_own_id(std::move(own_id)) {}

bool AnnouncingStore::has(const Identifier& identifier) const {
    _check_running();
    return m_store->has(identifier);
}

optional<IDataSource::Data> AnnouncingStore::get(const Identifier& identifier) const {
    _check_running();
    return m_store->get(identifier);
}

void AnnouncingStore::put(const Identifier& identifier, const Data& body) const {
    _check_running();

    if (nullptr != m_storage_gate) {
        m_storage_gate->wait_for_room();
    }

    m_store->put(identifier, body);
    Channel::post(DataStored{identifier, m_own_id, body.size()});
}

bool AnnouncingStore::remove(const Identifier& identifier) const {
    return m_store->remove(identifier);
}

uintmax_t AnnouncingStore::size() const {
    return m_store->size();
}

vector<IDataSource::Held> AnnouncingStore::held() const {
    return m_store->held();
}

IDataSource::Identifiers AnnouncingStore::starting_with(const HashPrefix& prefix) const {
    return m_store->starting_with(prefix);
}

void AnnouncingStore::stop() noexcept {
    m_stopped = true;
}

void AnnouncingStore::_check_running() const {
    if (m_stopped) {
        throw runtime_error("Nothing more is stored or read, as this store was stopped");
    }
}

} // namespace storage
