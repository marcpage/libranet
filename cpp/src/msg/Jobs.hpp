#pragma once

#include <functional>
#include <future>
#include <list>
#include <mutex>
#include <string>

namespace msg {

// Runs jobs in the background, each on a thread of its own, until stopped.
class Jobs {
public:
    using Job = std::function<void()>;
    using Logger = std::function<void(std::string)>;

    explicit Jobs(Logger logger = nullptr);
    ~Jobs();

    // Any thread may call it, a job's too. Does nothing once stopping. A job
    // that throws is logged.
    void start(Job job);
    // Waits for the jobs running, so a job must not call it.
    void stop();

    Jobs(const Jobs&) = delete;
    Jobs& operator=(const Jobs&) = delete;
    Jobs(Jobs&&) = delete;
    Jobs& operator=(Jobs&&) = delete;

private:
    Logger m_logger;
    std::mutex m_mutex;
    bool m_stopping = false;                // Guarded by m_mutex
    std::list<std::future<void>> m_started; // Guarded: some may have ended

    void _run(const Job& job) const;
};

} // namespace msg
