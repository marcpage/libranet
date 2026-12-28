#pragma once

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <string>

#include "Identifier.hpp"
#include "msg/AsyncChannel.hpp"
#include "msg/IMessage.hpp"

namespace storage {

// Wakes each request waiting for content as the content is stored.
class Arrivals {
public:
    using Clock = std::chrono::steady_clock;
    // Whether the content waited for is already here.
    using IsHere = std::function<bool()>;

    Arrivals();
    // Lets each request waiting go, and waits for each to leave.
    ~Arrivals();

    // Whether identifier's content is here by deadline: at once when is_here
    // says so, and otherwise once it is stored. is_here is asked once, when
    // no arrival can be missed any longer, so what the store lacks is best
    // looked for, and asked for, there. Once stopped, nothing is waited for.
    // Throws what is_here throws.
    [[nodiscard]] bool await(const Identifier& identifier, Clock::time_point deadline,
                             const IsHere& is_here);

    // Lets each request waiting go, and each that comes after.
    void stop();

    // Its channel's thread holds this object, so it is neither copied nor
    // moved.
    Arrivals(const Arrivals&) = delete;
    Arrivals& operator=(const Arrivals&) = delete;
    Arrivals(Arrivals&&) = delete;
    Arrivals& operator=(Arrivals&&) = delete;

private:
    enum class State : std::uint8_t {
        Waiting,
        Arrived,
    };

    // The state of what each request waits for, by its identifier.
    using Awaited = std::multimap<std::string, State>;

    std::mutex m_mutex;
    std::condition_variable m_changed;
    Awaited m_awaited;      // Guarded by m_mutex
    bool m_stopped = false; // Guarded by m_mutex

    // Made last, and so stopped first.
    msg::AsyncChannel m_channel;

    [[nodiscard]] Awaited::iterator _expect(const Identifier& identifier);
    [[nodiscard]] bool _wait_for(Awaited::const_iterator awaited, Clock::time_point deadline);
    void _forget(Awaited::const_iterator awaited);
    void _handle(const msg::IMessage::Ptr& message);
};

} // namespace storage
