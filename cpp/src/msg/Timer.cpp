#include "Timer.hpp"

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <exception>
#include <mutex>
#include <string>
#include <thread>
#include <utility>

#include "Channel.hpp"
#include "logger/Logger.hpp"
#include "types/Check.hpp"

using std::exception;
using std::scoped_lock;
using std::string;
using std::thread;
using std::to_string;
using std::uint64_t;
using std::unique_lock;
using std::chrono::steady_clock;
using types::Check;

namespace msg {

Timer::Tick::operator string() const {
    return name + " tick " + to_string(count);
}

Timer::Timer(string name, Milliseconds interval_ms) {
    (void)Check::positive(interval_ms, "A timer's interval");

    m_thread = thread([this, name = std::move(name), interval_ms] {
        using Clock = steady_clock;
        auto due = Clock::now() + interval_ms;
        uint64_t count = 0;
        unique_lock lock(m_mutex);

        // Each tick is due an interval after the one before, so the ticks
        // do not drift. A tick that came too late to be posted in time is
        // let go, rather than posted in a burst with the ones after it.
        while (!m_wake.wait_until(lock, due, [this] { return !m_running; })) {
            lock.unlock();
            ++count;
            Channel::post(name, Tick{name, count});
            due += interval_ms;

            const auto now = Clock::now();

            if (due <= now) {
                due = now + interval_ms;
            }

            lock.lock();
        }
    });
}

Timer::~Timer() {
    // A thread that cannot be stopped would outlive this object, so then
    // nothing is safe but to end the program, as std::thread's destructor
    // would.
    try {
        stop();
    } catch (const exception& error) {
        lFatal << "Could not stop a timer's thread:" << error.what();
    }
}

void Timer::stop() {
    {
        const scoped_lock lock(m_mutex);
        m_running = false;
    }

    m_wake.notify_one();

    if (m_thread.joinable()) {
        m_thread.join();
    }
}

} // namespace msg
