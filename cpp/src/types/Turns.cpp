#include "Turns.hpp"

#include <mutex>
#include <optional>
#include <utility>

#include "logger/Logger.hpp"

using std::exchange;
using std::nullopt;
using std::optional;
using std::scoped_lock;
using std::unique_lock;

namespace types {

Turns::Turn::Turn(Turns& turns) noexcept
    : m_turns(&turns) {}

Turns::Turn::Turn(Turn&& other) noexcept
    : m_turns(exchange(other.m_turns, nullptr)) {}

Turns::Turn::~Turn() {
    if (nullptr == m_turns) {
        return;
    }

    const scoped_lock lock(m_turns->m_mutex);

    m_turns->_leave();
}

Turns::~Turns() {
    stop();

    unique_lock lock(m_mutex);

    m_changed.wait(lock, [this] { return m_left == m_asked; });
}

optional<Turns::Turn> Turns::wait_for_turn() {
    unique_lock lock(m_mutex);
    const auto place = m_asked++;
    const auto is_let_go = [this, place] { return m_stopped || place == m_left; };

    if (!is_let_go()) {
        lDebug << "Waiting for a turn";
        m_changed.wait(lock, is_let_go);
    }

    if (m_stopped) {
        _leave();
        return nullopt;
    }

    return Turn(*this);
}

void Turns::stop() {
    const scoped_lock lock(m_mutex);

    m_stopped = true;
    m_changed.notify_all();
}

// Notifies while locked, so that the destructor, which waits for this, cannot
// go on to destroy what is notified before it is.
void Turns::_leave() noexcept {
    ++m_left;
    m_changed.notify_all();
}

} // namespace types
