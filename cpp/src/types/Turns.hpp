#pragma once

#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <optional>

namespace types {

// Lets one caller at a time go, in the order they asked. Any thread may use
// it.
class Turns {
public:
    // The next caller goes once it is destroyed.
    class Turn {
    public:
        Turn(Turn&& other) noexcept;
        ~Turn();

        Turn(const Turn&) = delete;
        Turn& operator=(const Turn&) = delete;
        Turn& operator=(Turn&&) = delete;

    private:
        friend class Turns;

        Turns* m_turns; // Null once moved from

        explicit Turn(Turns& turns) noexcept;
    };

    Turns() = default;
    // Stops, and waits for each caller to leave and for the turn held to end.
    ~Turns();

    // Returns once every caller that asked before has had its turn, or with
    // none once stopped. A thread holding a turn must not ask for another.
    [[nodiscard]] std::optional<Turn> wait_for_turn();

    // Lets each caller waiting go without a turn, and each that comes after.
    // The turn held goes on until it ends.
    void stop();

    Turns(const Turns&) = delete;
    Turns& operator=(const Turns&) = delete;
    Turns(Turns&&) = delete;
    Turns& operator=(Turns&&) = delete;

private:
    std::mutex m_mutex;
    std::condition_variable m_changed;
    std::uint64_t m_asked = 0; // Guarded by m_mutex; callers, ever
    std::uint64_t m_left = 0;  // Guarded by m_mutex; those of them done
    bool m_stopped = false;    // Guarded by m_mutex

    // m_mutex must be held.
    void _leave() noexcept;
};

} // namespace types
