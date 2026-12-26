#pragma once

#include <functional>
#include <stdexcept>
#include <string>
#include <typeindex>
#include <typeinfo>
#include <utility>

#include "IMessage.hpp"
#include "Message.hpp"

namespace msg {

// What an AsyncChannel calls for one type of message.
class Handler {
public:
    template<typename Type>
    using Function = std::function<void(const Type&)>;

    // Of what is posted under Type::name. Throws std::invalid_argument for no
    // function.
    template<typename Type>
    [[nodiscard]] static Handler of(Function<Type> function);

    // Of what is posted under name, for a type with none of its own, as
    // Timer::Tick.
    template<typename Type>
    [[nodiscard]] static Handler of(std::string name, Function<Type> function);

    [[nodiscard]] const std::string& name() const noexcept;
    // The type of message it takes, as typeid() gives it.
    [[nodiscard]] std::type_index type() const noexcept;

    // For a message of type() alone.
    void handle(const IMessage::Ptr& message) const;

private:
    using MessageFunction = std::function<void(const IMessage::Ptr&)>;

    std::string m_name;
    std::type_index m_type;
    MessageFunction m_function;

    Handler(std::string name, std::type_index type, MessageFunction call);
};

template<typename Type>
Handler Handler::of(Function<Type> function) {
    return of<Type>(Type::name, std::move(function));
}

template<typename Type>
Handler Handler::of(std::string name, Function<Type> function) {
    if (nullptr == function) {
        throw std::invalid_argument("A handler needs a function");
    }

    auto unwrap = [function = std::move(function)](const IMessage::Ptr& message) {
        if (const auto* const value = value_of<Type>(message)) {
            function(*value);
        }
    };

    return Handler(std::move(name), typeid(Message<Type>), std::move(unwrap));
}

inline Handler::Handler(std::string name, std::type_index type, MessageFunction call)
    : m_name(std::move(name))
    , m_type(type)
    , m_function(std::move(call)) {}

inline const std::string& Handler::name() const noexcept {
    return m_name;
}

inline std::type_index Handler::type() const noexcept {
    return m_type;
}

inline void Handler::handle(const IMessage::Ptr& message) const {
    m_function(message);
}

} // namespace msg
