#include "Worker.hpp"

#include <exception>
#include <mutex>
#include <thread>
#include <utility>
#include <variant>

#include "logger/Logger.hpp"
#include "types/Check.hpp"

using backup::Worker;
using std::exception;
using std::get_if;
using std::scoped_lock;
using std::thread;
using std::unique_lock;
using types::Check;

namespace {

// Does work, and logs what it throws.
void run(const Worker::Work& work) {
    try {
        work();
    } catch (const exception& error) {
        lErr << "A backup worker could not finish its work:" << error.what();
    }
}

// What find_next gives to do next, or nothing until woken, once logged, when
// it throws.
Worker::Next next_from(const Worker::FindNext& find_next) {
    try {
        return find_next();
    } catch (const exception& error) {
        lErr << "A backup worker could not find its next work:" << error.what();
    }

    return Worker::Due();
}

} // namespace

namespace backup {

Worker::Worker(FindNext find_next)
    : m_find_next(Check::present(std::move(find_next), "A worker's owner")) {
    m_thread = thread([this] { _run(); });
}

Worker::~Worker() {
    // A thread that cannot be stopped would outlive this object, so then
    // nothing is safe but to end the program, as thread's destructor would.
    try {
        stop();
    } catch (const exception& error) {
        lFatal << "Could not stop a backup worker's thread:" << error.what();
    }
}

void Worker::wake() {
    {
        const scoped_lock lock(m_mutex);
        m_woken = true;
    }

    m_wake.notify_one();
}

void Worker::stop() {
    {
        const scoped_lock lock(m_mutex);
        m_stopping = true;
    }

    m_wake.notify_one();

    if (m_thread.joinable()) {
        m_thread.join();
    }
}

void Worker::_run() {
    while (_may_ask()) {
        const auto next = next_from(m_find_next);

        if (const auto* work = get_if<Work>(&next)) {
            run(*work);
        }

        if (const auto* due = get_if<Due>(&next)) {
            _wait(*due);
        }
    }
}

bool Worker::_may_ask() {
    const scoped_lock lock(m_mutex);

    // Forgotten before m_find_next is called, not after: a wake that comes
    // while it answers may be for what the answer leaves out.
    m_woken = false;
    return !m_stopping;
}

void Worker::_wait(const Due& due) {
    const auto is_wanted = [this] { return m_woken || m_stopping; };
    unique_lock lock(m_mutex);

    if (due.has_value()) {
        (void)m_wake.wait_until(lock, *due, is_wanted);
        return;
    }

    m_wake.wait(lock, is_wanted);
}

} // namespace backup
