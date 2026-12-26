#include "Jobs.hpp"

#include <chrono>
#include <exception>
#include <future>
#include <list>
#include <mutex>
#include <string>
#include <utility>

using std::exception;
using std::future;
using std::future_status;
using std::list;
using std::scoped_lock;
using std::string;
using std::terminate;
using std::chrono::milliseconds;

namespace msg {

Jobs::Jobs(Logger logger)
    : m_logger(std::move(logger)) {}

Jobs::~Jobs() {
    // A job that cannot be waited for would outlive this object, so then
    // nothing is safe but to end the program, as thread's destructor would.
    try {
        stop();
    } catch (const exception&) {
        terminate();
    }
}

void Jobs::start(Job job) {
    const scoped_lock lock(m_mutex);

    if (m_stopping) {
        return;
    }

    m_started.remove_if([](const future<void>& started) {
        return future_status::ready == started.wait_for(milliseconds::zero());
    });
    m_started.push_back(
        std::async(std::launch::async, [this, job = std::move(job)] { _run(job); }));
}

void Jobs::stop() {
    // No job starts once it is stopping, so those taken are all there are.
    // They are waited for without the lock, which one may need to call
    // start().
    list<future<void>> jobs;

    {
        const scoped_lock lock(m_mutex);
        m_stopping = true;
        jobs.swap(m_started);
    }

    for (const auto& job : jobs) {
        job.wait();
    }
}

void Jobs::_run(const Job& job) const {
    try {
        job();
    } catch (const exception& error) {
        if (m_logger) {
            m_logger(string("A job could not finish: ") + error.what());
        }
    }
}

} // namespace msg
