#include "Channel.hpp"

#include <algorithm>
#include <cstddef>
#include <map>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "IMessage.hpp"

using std::invalid_argument;
using std::map;
using std::mutex;
using std::optional;
using std::remove;
using std::scoped_lock;
using std::size_t;
using std::sort;
using std::string;
using std::unique;
using std::vector;

namespace msg {

map<string, vector<Channel*>> Channel::m_channels;
mutex Channel::m_channel_lock;

Channel::Channel(const string& name)
    : Channel(vector<string>{name}) {}

Channel::Channel(vector<string> names)
    : m_names(std::move(names)) {
    if (m_names.empty()) {
        throw invalid_argument("A channel must listen on at least one name");
    }

    sort(m_names.begin(), m_names.end());
    m_names.erase(unique(m_names.begin(), m_names.end()), m_names.end());

    const scoped_lock lock(m_channel_lock);

    for (const auto& name : m_names) {
        m_channels[name].push_back(this);
    }
}

Channel::~Channel() {
    const scoped_lock lock(m_channel_lock);

    for (const auto& name : m_names) {
        const auto entry = m_channels.find(name);

        if (entry == m_channels.end()) {
            continue;
        }

        auto& channel_list = entry->second;

        channel_list.erase(remove(channel_list.begin(), channel_list.end(), this),
                           channel_list.end());

        if (channel_list.empty()) {
            m_channels.erase(entry);
        }
    }
}

bool Channel::empty() const {
    return m_message_queue.empty();
}

size_t Channel::size() const {
    return m_message_queue.size();
}

optional<IMessage::Ptr> Channel::next_message(Milliseconds timeout_ms) {
    if (timeout_ms <= wait_forever) {
        return m_message_queue.pop();
    }

    return m_message_queue.pop(timeout_ms);
}

void Channel::post_message(const string& name, const IMessage::Ptr& message) {
    const scoped_lock lock(m_channel_lock);
    const auto entry = m_channels.find(name);

    if (entry == m_channels.end()) {
        return; // no subscribers
    }

    for (Channel* channel : entry->second) {
        channel->m_message_queue.push(message);
    }
}

} // namespace msg
