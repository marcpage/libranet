#pragma once

#include <atomic>
#include <functional>
#include <string>
#include <thread>
#include <vector>

#include "Channel.hpp"
#include "Handler.hpp"
#include "IMessage.hpp"

namespace msg {

// Hands each message to its callback, on a thread of its own. A callback that
// throws is logged.
class AsyncChannel : public Channel {
public:
    using Callback = std::function<void(IMessage::Ptr)>;

    AsyncChannel(const std::string& name, Callback callback);
    AsyncChannel(std::vector<std::string> names, Callback callback);
    // Listens on the name of each of handlers, and hands each message to the
    // one for its type. One of a type with none is logged. Throws
    // std::invalid_argument for no handlers, or two for one type.
    explicit AsyncChannel(const std::vector<Handler>& handlers);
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
