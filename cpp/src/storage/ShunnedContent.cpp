#include "ShunnedContent.hpp"

#include <mutex>

#include "DataShunned.hpp"
#include "Identifier.hpp"
#include "msg/Channel.hpp"

using msg::Channel;
using std::scoped_lock;

namespace storage {

ShunnedContent::ShunnedContent(const Identifiers& identifiers)
    : m_shunned(identifiers.begin(), identifiers.end()) {}

bool ShunnedContent::includes(const Identifier& identifier) const {
    const scoped_lock lock(m_mutex);

    return 0 != m_shunned.count(identifier);
}

void ShunnedContent::shun(const Identifier& identifier) {
    {
        const scoped_lock lock(m_mutex);

        if (!m_shunned.insert(identifier).second) {
            return;
        }
    }

    // Once it is on the list, so that no part that hears of it can still find
    // it missing there.
    Channel::post(DataShunned{identifier});
}

} // namespace storage
