#include "Received.hpp"

#include <cstddef>
#include <optional>

#include "DataStored.hpp"
#include "IDataSource.hpp"
#include "Identifier.hpp"
#include "msg/Channel.hpp"

using msg::Channel;
using std::optional;
using std::size_t;

namespace storage {

Received store_received(const IDataSource& store, const Identifier& identifier,
                        const IDataSource::Data& body, size_t limit,
                        const optional<Identifier>& node) {
    if (!identifier.content_of(body, limit)) {
        return Received::NotContent;
    }

    if (store.has(identifier)) {
        return Received::AlreadyHeld;
    }

    store.put(identifier, body);
    Channel::post(DataStored::name, DataStored{identifier, node, body.size()});
    return Received::Stored;
}

} // namespace storage
