#pragma once

#include <atomic>
#include <functional>
#include <string>
#include <thread>
#include <vector>

#include "Channel.hpp"
#include "IMessage.hpp"

namespace msg {

// Hands each message to its callback, on a thread of its own. A callback that
// throws is logged.
class AsyncChannel : public Channel {
public:
    using Callback = std::function<void(IMessage::Ptr)>;

    AsyncChannel(const std::string& name, Callback callback);
    AsyncChannel(std::vector<std::string> names, Callback callback);
    ~AsyncChannel();

    void stop();

    AsyncChannel(const AsyncChannel&) = delete;
    AsyncChannel& operator=(const AsyncChannel&) = delete;
    AsyncChannel(AsyncChannel&&) = delete;
    AsyncChannel& operator=(AsyncChannel&&) = delete;

private:
    std::thread m_thread;
    std::atomic<bool> m_running;
    Callback m_callback;
};

} // namespace msg
