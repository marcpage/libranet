#include "Jobs.hpp"

#include <chrono>
#include <exception>
#include <future>
#include <list>
#include <mutex>
#include <utility>

#include "logger/Logger.hpp"

using msg::Jobs;
using std::async;
using std::exception;
using std::future;
using std::future_status;
using std::launch;
using std::list;
using std::scoped_lock;
using std::chrono::milliseconds;

namespace {

// Runs job, and logs what it throws.
void run(const Jobs::Job& job) {
    try {
        job();
    } catch (const exception& error) {
        lErr << "A job could not finish:" << error.what();
    }
}

} // namespace

namespace msg {

Jobs::~Jobs() {
    // A job that cannot be waited for would outlive this object, so then
    // nothing is safe but to end the program, as thread's destructor would.
    try {
        stop();
    } catch (const exception& error) {
        lFatal << "Could not stop the jobs running:" << error.what();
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
        async(launch::async, [job = std::move(job)] { run(job); }));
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

} // namespace msg
