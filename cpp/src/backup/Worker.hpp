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
    using Owner = std::function<Next()>;

    // Asks owner for work at once, so what owner uses must be ready. Work that
    // throws is logged. An owner that throws is too, and is not asked again
    // until the worker is woken.
    explicit Worker(Owner owner);
    ~Worker();

    // Has the owner asked again without waiting for what is due. Any thread
    // may call it, the worker's too.
    void wake();
    // Waits for the work under way, so work must not call it.
    void stop();

    Worker(const Worker&) = delete;
    Worker& operator=(const Worker&) = delete;
    Worker(Worker&&) = delete;
    Worker& operator=(Worker&&) = delete;

private:
    Owner m_owner;
    std::mutex m_mutex;
    std::condition_variable m_wake;
    bool m_woken = false;    // Guarded by m_mutex
    bool m_stopping = false; // Guarded by m_mutex
    std::thread m_thread;

    void _run();
    [[nodiscard]] bool _may_ask();
    [[nodiscard]] Next _ask() const;
    // Until due, or until woken or told to stop.
    void _wait(const Due& due);
};

} // namespace backup
