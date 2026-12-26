#pragma once

#include <functional>
#include <string>
#include <utility>

#include "AsyncChannel.hpp"
#include "IMessage.hpp"
#include "Message.hpp"
#include "logger/Logger.hpp"

namespace msg {

template<typename Type>
class AsyncChannelOf : public AsyncChannel {
public:
    using TypeCallback = std::function<void(Type)>;

    AsyncChannelOf(const std::string& name, TypeCallback callback);
    ~AsyncChannelOf();

    // Its callback holds this object, so it is neither copied nor moved.
    AsyncChannelOf(const AsyncChannelOf&) = delete;
    AsyncChannelOf& operator=(const AsyncChannelOf&) = delete;
    AsyncChannelOf(AsyncChannelOf&&) = delete;
    AsyncChannelOf& operator=(AsyncChannelOf&&) = delete;

private:
    TypeCallback m_type_callback;

    void _handle(const IMessage::Ptr& message);
};

template<typename Type>
AsyncChannelOf<Type>::AsyncChannelOf(const std::string& name, TypeCallback callback)
    : AsyncChannel(
          name, [this](const IMessage::Ptr& message) { _handle(message); })
    , m_type_callback(std::move(callback)) {}

template<typename Type>
AsyncChannelOf<Type>::~AsyncChannelOf() {
    stop();
}

template<typename Type>
inline void AsyncChannelOf<Type>::_handle(const IMessage::Ptr& message) {
    if (nullptr == message) {
        lErr << "We got a null message";
        return;
    }

    if (const auto* typed = dynamic_cast<Message<Type>*>(message.get())) {
        m_type_callback(typed->value());
        return;
    }

    lErr << "Message was of unexpected type:" << message->to_string();
}

} // namespace msg
