#include "Arrivals.hpp"

#include <exception>
#include <mutex>
#include <string>

#include "DataStored.hpp"
#include "Identifier.hpp"
#include "logger/Logger.hpp"
#include "msg/IMessage.hpp"
#include "msg/Message.hpp"

using msg::IMessage;
using msg::value_of;
using std::exception;
using std::scoped_lock;
using std::string;
using std::unique_lock;
using storage::DataStored;

// The thread takes this event, which other files post, so nothing here would
// make its message's virtual to_string(), which value_of<>() casts to.
template class msg::Message<DataStored>;

namespace {

// Reports what the thread could not handle.
void log_error(const string& text) {
    lErr << text;
}

} // namespace

namespace storage {

Arrivals::Arrivals()
    : m_channel(DataStored::name, [this](const IMessage::Ptr& message) { _take(message); },
                log_error) {}

Arrivals::~Arrivals() {
    stop();

    unique_lock lock(m_mutex);

    m_changed.wait(lock, [this] { return m_awaited.empty(); });
}

bool Arrivals::await(const Identifier& identifier, Clock::time_point deadline,
                     const IsHere& is_here) {
    const auto awaited = _expect(identifier);
    bool arrived = false;

    try {
        arrived = is_here() || _wait_for(awaited, deadline);
    } catch (const exception&) {
        _forget(awaited);
        throw;
    }

    _forget(awaited);
    return arrived;
}

void Arrivals::stop() {
    const scoped_lock lock(m_mutex);

    m_stopped = true;
    m_changed.notify_all();
}

// A request waits for identifier's content from now, until it is forgotten.
Arrivals::Awaited::iterator Arrivals::_expect(const Identifier& identifier) {
    const scoped_lock lock(m_mutex);

    return m_awaited.emplace(identifier.to_string(), State::Waiting);
}

// Whether what awaited waits for arrives by deadline, and before this is
// stopped.
bool Arrivals::_wait_for(Awaited::const_iterator awaited, Clock::time_point deadline) {
    unique_lock lock(m_mutex);

    m_changed.wait_until(lock, deadline, [this, awaited] {
        return m_stopped || State::Arrived == awaited->second;
    });
    return State::Arrived == awaited->second;
}

// The request awaited stands for waits no longer.
void Arrivals::_forget(Awaited::const_iterator awaited) {
    const scoped_lock lock(m_mutex);

    m_awaited.erase(awaited);

    // While locked, so that the destructor, which waits for this, cannot go
    // on to destroy what is notified before it is.
    if (m_stopped) {
        m_changed.notify_all();
    }
}

// Wakes each request waiting for what was stored.
void Arrivals::_take(const IMessage::Ptr& message) {
    const auto* const stored = value_of<DataStored>(message);

    if (nullptr == stored) {
        log_error("Not content newly stored: " + message->to_string());
        return;
    }

    const scoped_lock lock(m_mutex);
    const auto [first, last] = m_awaited.equal_range(stored->identifier.to_string());

    if (first == last) {
        return;
    }

    for (auto awaited = first; awaited != last; ++awaited) {
        awaited->second = State::Arrived;
    }

    m_changed.notify_all();
}

} // namespace storage
