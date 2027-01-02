#pragma once

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <mutex>
#include <optional>

#include "StorageFull.hpp"
#include "msg/AsyncChannel.hpp"

namespace storage {

// Holds back what the node stores of its own while storage is full
// (HighLevelDesign §4.5). It hears only what is said once it is made, so it is
// made before what says whether storage is full.
class StorageGate {
public:
    using Milliseconds = std::chrono::milliseconds;

    // The Python node's default.
    static constexpr Milliseconds default_stall_ms = std::chrono::hours(1);

    // stall_ms is backup.storage_stall_seconds. Throws std::invalid_argument
    // unless it is more than zero.
    explicit StorageGate(Milliseconds stall_ms = default_stall_ms);
    // Lets each caller waiting go, and waits for each to leave.
    ~StorageGate();

    // Returns once there is room to store one more object: at once, unless
    // storage is full, or it is not yet known whether it is. Throws
    // std::runtime_error when that lasts for all of stall_ms, or once stopped.
    void wait_for_room();

    // Lets each caller waiting go, and each that comes after.
    void stop();

    // Its channel's thread holds this object, so it is neither copied nor
    // moved.
    StorageGate(const StorageGate&) = delete;
    StorageGate& operator=(const StorageGate&) = delete;
    StorageGate(StorageGate&&) = delete;
    StorageGate& operator=(StorageGate&&) = delete;

private:
    Milliseconds m_stall_ms;
    std::mutex m_mutex;
    std::condition_variable m_changed;
    std::optional<bool> m_full; // Guarded by m_mutex; unset until it is said
    std::size_t m_waiting = 0;  // Guarded by m_mutex; callers
    bool m_stopped = false;     // Guarded by m_mutex

    // Made last, and so stopped first.
    msg::AsyncChannel m_channel;

    void _handle(const StorageFull& storage);
};

} // namespace storage
