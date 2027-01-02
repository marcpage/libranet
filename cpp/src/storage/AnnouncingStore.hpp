#pragma once

#include <atomic>
#include <cstdint>
#include <optional>
#include <vector>

#include "HashPrefix.hpp"
#include "IDataSource.hpp"
#include "Identifier.hpp"
#include "StorageGate.hpp"

namespace storage {

// Where the node stores what it makes itself. Each object waits for room, where
// it is given a storage gate, goes into another store, and is then posted as
// data.stored.
class AnnouncingStore : public IDataSource {
public:
    // own_id is this node's. storage_gate must outlive this. Throws
    // std::invalid_argument for no store.
    AnnouncingStore(IDataSource::Ptr store, Identifier own_id, StorageGate& storage_gate);
    // For what a page waits for, which is stored even while storage is full, as
    // an upload is. Throws as above.
    AnnouncingStore(IDataSource::Ptr store, Identifier own_id);

    // Throws std::runtime_error once stopped.
    [[nodiscard]] bool has(const Identifier& identifier) const override;
    // Throws std::runtime_error once stopped.
    [[nodiscard]] std::optional<Data> get(const Identifier& identifier) const override;
    // Throws std::runtime_error once stopped, and what waiting for room and
    // the store throw. Nothing is posted then.
    void put(const Identifier& identifier, const Data& body) const override;
    [[nodiscard]] bool remove(const Identifier& identifier) const override;
    [[nodiscard]] std::uintmax_t size() const override;
    [[nodiscard]] std::vector<Held> held() const override;
    [[nodiscard]] Identifiers starting_with(const HashPrefix& prefix) const override;

    // Has has(), get(), and put() throw, to end the work that uses this. Any
    // thread may call it. A put() waiting for room waits on, until the storage
    // gate is stopped too.
    void stop() noexcept;

    ~AnnouncingStore() override = default;

    AnnouncingStore(const AnnouncingStore&) = delete;
    AnnouncingStore& operator=(const AnnouncingStore&) = delete;
    AnnouncingStore(AnnouncingStore&&) = delete;
    AnnouncingStore& operator=(AnnouncingStore&&) = delete;

private:
    IDataSource::Ptr m_store;
    Identifier m_own_id;
    StorageGate* m_storage_gate = nullptr; // Null where nothing waits for room
    std::atomic<bool> m_stopped{false};

    void _check_running() const;
};

} // namespace storage
