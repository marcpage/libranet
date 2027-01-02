#pragma once

#include <chrono>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <optional>
#include <thread>
#include <variant>

namespace backup {

// Does what its owner gives it, a piece at a time, on a thread of its own.
class Worker {
public:
    using Clock = std::chrono::steady_clock;
    using Work = std::function<void()>;
    // When to ask for work again. None waits to be woken.
    using Due = std::optional<Clock::time_point>;
    using Next = std::variant<Work, Due>;
    // Called on the worker's thread, whenever it has nothing to do.
    using FindNext = std::function<Next()>;

    // Calls find_next at once, so what it uses must be ready. Work that throws
    // is logged. So is a find_next that throws, which is then called again
    // only once woken.
    explicit Worker(FindNext find_next);
    ~Worker();

    // Has find_next called again at once. Any thread may call it, even the
    // worker's.
    void wake();
    // Waits for the work under way, so work must not call it.
    void stop();

    Worker(const Worker&) = delete;
    Worker& operator=(const Worker&) = delete;
    Worker(Worker&&) = delete;
    Worker& operator=(Worker&&) = delete;

private:
    FindNext m_find_next;
    std::mutex m_mutex;
    std::condition_variable m_wake;
    bool m_woken = false;    // Guarded by m_mutex
    bool m_stopping = false; // Guarded by m_mutex
    std::thread m_thread;

    void _run();
    [[nodiscard]] bool _may_ask();
    // Until due, or until woken or told to stop.
    void _wait(const Due& due);
};

} // namespace backup
