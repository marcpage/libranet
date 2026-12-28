#include "AsyncChannel.hpp"

#include <algorithm>
#include <exception>
#include <iterator>
#include <map>
#include <stdexcept>
#include <string>
#include <thread>
#include <typeindex>
#include <typeinfo> // IWYU pragma: keep (typeid)
#include <utility>
#include <vector>

#include "Channel.hpp"
#include "Handler.hpp"
#include "IMessage.hpp"
#include "logger/Logger.hpp"
#include "types/Check.hpp"

using msg::AsyncChannel;
using msg::Handler;
using msg::IMessage;
using std::back_inserter;
using std::exception;
using std::inserter;
using std::invalid_argument;
using std::map;
using std::pair;
using std::string;
using std::thread;
using std::transform;
using std::type_index;
using std::vector;
using types::Check;

namespace {

// The name each of handlers listens on.
vector<string> names_of(const vector<Handler>& handlers) {
    vector<string> names;

    names.reserve(handlers.size());
    transform(handlers.begin(), handlers.end(), back_inserter(names),
              [](const Handler& handler) { return handler.name(); });
    return names;
}

// Hands each message to the one of handlers for its type. Throws
// invalid_argument when two are for one type.
AsyncChannel::Callback dispatch_to(const vector<Handler>& handlers) {
    map<type_index, Handler> by_type;

    transform(handlers.begin(), handlers.end(), inserter(by_type, by_type.end()),
              [](const Handler& handler) { return pair(handler.type(), handler); });

    if (by_type.size() != handlers.size()) {
        throw invalid_argument("A channel takes one handler for each type of message");
    }

    return [by_type = std::move(by_type)](const IMessage::Ptr& message) {
        const IMessage& posted = *message;
        const auto handler = by_type.find(typeid(posted));

        if (by_type.end() == handler) {
            lWarn << "No handler takes a message of this type:" << posted.to_string();
            return;
        }

        handler->second.handle(message);
    };
}

} // namespace

namespace msg {

AsyncChannel::AsyncChannel(const string& name, Callback callback)
    : AsyncChannel(vector<string>{name}, std::move(callback)) {}

AsyncChannel::AsyncChannel(vector<string> names, Callback callback)
    : Channel(std::move(names))
    , m_running(true)
    , m_callback(Check::present(std::move(callback), "A channel's callback")) {
    m_thread = thread([this] {
        while (m_running) {
            auto message = next_message();

            if (!m_running || nullptr == message || !message.has_value()) {
                continue;
            }

            try {
                m_callback(message.value());
            } catch (const exception& error) {
                lErr << "AsyncChannel call error:" << error.what();
            }
        }
    });
}

AsyncChannel::AsyncChannel(const vector<Handler>& handlers)
    : AsyncChannel(names_of(handlers), dispatch_to(handlers)) {}

AsyncChannel::~AsyncChannel() {
    // Ensure thread is stopped before destruction. A worker that cannot be
    // stopped would outlive this object, so then nothing is safe but to end
    // the program, as thread's destructor would.
    try {
        stop();
    } catch (const exception& error) {
        lFatal << "Could not stop a channel's thread:" << error.what();
    }
}

void AsyncChannel::stop() {
    if (!m_running) {
        return;
    }

    // signal thread to stop and then send an empty message to wake it up
    m_running = false;
    m_message_queue.push(IMessage::Ptr());

    if (m_thread.joinable()) {
        m_thread.join(); // Wait for thread to finish
    }
}

} // namespace msg
