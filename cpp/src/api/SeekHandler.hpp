#pragma once

#include <cstddef>

#include "ServedBody.hpp"
#include "http/Request.hpp"
#include "http/Response.hpp"
#include "protocol/Body.hpp"
#include "protocol/SeekList.hpp"
#include "types/Constants.hpp"
#include "web/ConnectionInfo.hpp"

namespace api {

// GET and POST of /data/seek (HttpApi §10.7). A POST is only logged, for now.
class SeekHandler {
public:
    // max_decompressed_list_bytes is the most a list posted may decompress to, and the list
    // served is sent in fewer than max_served_bytes.
    explicit SeekHandler(
        std::size_t max_decompressed_list_bytes = types::max_decompressed_list_size,
        std::size_t max_served_bytes = protocol::Body::max_size);

    // Any thread may call it. Throws what protocol::SeekList::body() throws.
    void set_list(const protocol::SeekList& new_list);

    void operator()(const http::Request& request, http::Response& response,
                    const web::ConnectionInfo& connection) const;

    ~SeekHandler() = default;

    SeekHandler(const SeekHandler&) = delete;
    SeekHandler& operator=(const SeekHandler&) = delete;
    SeekHandler(SeekHandler&&) = delete;
    SeekHandler& operator=(SeekHandler&&) = delete;

private:
    std::size_t m_max_decompressed_list_bytes;
    std::size_t m_max_served_bytes;
    ServedBody m_body;
};

} // namespace api
