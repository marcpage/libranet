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

// Where the node stores what it makes itself: another store, which each object
// waits for room to be put in, and is posted as data.stored once it is.
class AnnouncingStore : public IDataSource {
public:
    // own_id is this node's, which what is stored is posted as from.
    // storage_gate must outlive this. Throws std::invalid_argument for no
    // store.
    AnnouncingStore(IDataSource::Ptr store, Identifier own_id, StorageGate& storage_gate);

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

    // Has the next object asked about, read, or put refused, so that a build,
    // an export, or a backup ends there. It may be called from any thread. One waiting for
    // room waits on, until the storage gate is stopped too.
    void stop() noexcept;

    ~AnnouncingStore() override = default;

    AnnouncingStore(const AnnouncingStore&) = delete;
    AnnouncingStore& operator=(const AnnouncingStore&) = delete;
    AnnouncingStore(AnnouncingStore&&) = delete;
    AnnouncingStore& operator=(AnnouncingStore&&) = delete;

private:
    IDataSource::Ptr m_store;
    Identifier m_own_id;
    StorageGate* m_storage_gate;
    std::atomic<bool> m_stopped{false};

    void _check_running() const;
};

} // namespace storage
