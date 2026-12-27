#pragma once

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>

namespace msg {

// Posts a tick under a name every interval, from a thread of its own, until
// stopped.
class Timer {
public:
    using Milliseconds = std::chrono::milliseconds;

    // name tells apart the timers a channel listens to; count is from 1. A
    // plain struct, but for its conversion to text.
    struct Tick {
        // NOLINTBEGIN(misc-non-private-member-variables-in-classes)
        std::string name;
        std::uint64_t count{0};
        // NOLINTEND(misc-non-private-member-variables-in-classes)

        explicit operator std::string() const;
    };

    Timer(std::string name, Milliseconds interval_ms);
    ~Timer();

    void stop();

    Timer(const Timer&) = delete;
    Timer& operator=(const Timer&) = delete;
    Timer(Timer&&) = delete;
    Timer& operator=(Timer&&) = delete;

private:
    std::mutex m_mutex;
    std::condition_variable m_wake; // Wakes the thread to stop
    bool m_running{true};           // Guarded by m_mutex
    std::thread m_thread;
};

} // namespace msg
