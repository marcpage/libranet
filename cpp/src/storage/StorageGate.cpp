#include "StorageGate.hpp"

#include <chrono>
#include <mutex>
#include <stdexcept>
#include <string>
#include <vector>

#include "StorageFull.hpp"
#include "logger/Logger.hpp"
#include "msg/Handler.hpp"
#include "msg/Message.hpp"
#include "types/Check.hpp"
#include "types/SharedSettings.hpp"

using msg::Handler;
using std::runtime_error;
using std::scoped_lock;
using std::string;
using std::unique_lock;
using std::vector;
using std::chrono::steady_clock;
using storage::StorageFull;
using storage::StorageGate;
using types::Check;
using types::storage_stall_setting;

// The thread takes this event, which other files post, so nothing here would
// make its message's virtual to_string(), which value_of() casts to.
template class msg::Message<StorageFull>;

namespace storage {

StorageGate::StorageGate(Milliseconds stall_ms)
    : m_stall_ms(Check::positive(stall_ms, storage_stall_setting))
    , m_channel(vector<Handler>{
          Handler::of<StorageFull>([this](const StorageFull& storage) { _handle(storage); }),
      }) {}

StorageGate::~StorageGate() {
    stop();

    unique_lock lock(m_mutex);

    m_changed.wait(lock, [this] { return 0 == m_waiting; });
}

void StorageGate::wait_for_room() {
    const auto is_let_go = [this] { return m_stopped || false == m_full; };
    unique_lock lock(m_mutex);

    if (!is_let_go()) {
        lDebug << "Waiting for room in storage";
        ++m_waiting;
        m_changed.wait_until(lock, steady_clock::now() + m_stall_ms, is_let_go);
        --m_waiting;

        // While locked, so that the destructor, which waits for this, cannot
        // go on to destroy what is notified before it is.
        if (m_stopped) {
            m_changed.notify_all();
        }
    }

    if (m_stopped) {
        throw runtime_error("Nothing more is stored, as the node is stopping");
    }

    if (!m_full) {
        throw runtime_error(string("Whether storage is full was not known for all of ")
                            + storage_stall_setting);
    }

    if (*m_full) {
        throw runtime_error(string("Storage stayed full for all of ") + storage_stall_setting
                            + ", with no room made to store more");
    }
}

void StorageGate::stop() {
    const scoped_lock lock(m_mutex);

    m_stopped = true;
    m_changed.notify_all();
}

void StorageGate::_handle(const StorageFull& storage) {
    const scoped_lock lock(m_mutex);

    m_full = storage.full;
    m_changed.notify_all();
}

} // namespace storage
