#pragma once

#include <cstddef>
#include <string>
#include <vector>

#include "ServedBody.hpp"
#include "http/Request.hpp"
#include "http/Response.hpp"
#include "protocol/Body.hpp"
#include "protocol/NodeList.hpp"
#include "storage/Identifier.hpp"
#include "types/Constants.hpp"
#include "web/ConnectionInfo.hpp"

namespace api {

// GET and POST of /data/nodes (HttpApi §10.5). Until set_list(), the list
// served names only the node's own endpoints.
class NodesHandler {
public:
    // max_decompressed_list_bytes is the most a list posted may decompress to, and the list
    // served is sent in fewer than max_served_bytes. Throws
    // std::invalid_argument for an own endpoint that is not one.
    NodesHandler(const storage::Identifier& own_id, const std::vector<std::string>& own_endpoints,
                 std::size_t max_decompressed_list_bytes = types::max_decompressed_list_size,
                 std::size_t max_served_bytes = protocol::Body::max_size);

    // Any thread may call it.
    void set_list(const protocol::NodeList& new_list);

    // Throws std::bad_alloc if zlib runs out of memory.
    void operator()(const http::Request& request, http::Response& response,
                    const web::ConnectionInfo& connection) const;

    ~NodesHandler() = default;

    NodesHandler(const NodesHandler&) = delete;
    NodesHandler& operator=(const NodesHandler&) = delete;
    NodesHandler(NodesHandler&&) = delete;
    NodesHandler& operator=(NodesHandler&&) = delete;

private:
    std::size_t m_max_decompressed_list_bytes;
    std::size_t m_max_served_bytes;
    ServedBody m_body;
};

} // namespace api
