#pragma once

#include <csignal>
#include <string_view>

namespace node {

// SIGINT and SIGTERM, held back from the thread that makes this, and from
// each thread it then starts, until this is destroyed, for wait() to take.
class StopSignals {
public:
    // Throws std::system_error if they cannot be held back.
    StopSignals();
    ~StopSignals();

    // Waits for one of them, and says which.
    [[nodiscard]] std::string_view wait() const;

    StopSignals(const StopSignals&) = delete;
    StopSignals& operator=(const StopSignals&) = delete;
    StopSignals(StopSignals&&) = delete;
    StopSignals& operator=(StopSignals&&) = delete;

private:
    sigset_t m_signals{};
    sigset_t m_previous{};
};

} // namespace node
