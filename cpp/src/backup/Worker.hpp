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
    // When to ask for work again, or none for only once woken.
    using Due = std::optional<Clock::time_point>;
    using Next = std::variant<Work, Due>;
    // Called from the worker's thread, whenever it has nothing to do.
    using FindNext = std::function<Next()>;

    // Calls find_next at once, so what it uses must be ready. Work that throws
    // is logged. A find_next that throws is too, and is not called again until
    // the worker is woken.
    explicit Worker(FindNext find_next);
    ~Worker();

    // Has find_next called again without waiting for what is due. Any thread
    // may call it, the worker's too.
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
