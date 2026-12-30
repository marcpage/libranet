#pragma once

#include <chrono>
#include <cstddef>
#include <functional>

#include "http/Request.hpp"
#include "http/Response.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"
#include "types/Constants.hpp"
#include "types/SharedSettings.hpp"
#include "web/ConnectionInfo.hpp"
#include "web/Server.hpp"

namespace api {

// GET and PUT of /data/{algorithm}/{hash} (HttpApi §5, §7).
class DataHandler {
public:
    using Milliseconds = std::chrono::milliseconds;
    // As peer::Fetch::is_held_off(). Called from several threads at once.
    using IsHeldOff = std::function<bool(const storage::Identifier& identifier)>;
    // Whether the node is handing off identifier's content, to delete it.
    // Called from several threads at once.
    using IsDeparting = std::function<bool(const storage::Identifier& identifier)>;
    using Handler = web::Server::RequestHandler;

    // As sent (HttpApi §7.1).
    static constexpr std::size_t protocol_max_body_bytes = types::max_block_size;
    // As the Python node's is.
    static constexpr Milliseconds default_retry_after_ms = types::default_retry_after_ms;

    // With no is_held_off, no search is held off. Retry-After carries whole
    // seconds, so a client is told retry_after_ms rounded up to the second.
    // Throws std::invalid_argument for a negative retry_after_ms, or
    // max_body_bytes of zero or more than protocol_max_body_bytes. read_into answers a path
    // that goes on past the hash, /data/{algorithm}/{hash}/{path}; with none,
    // nothing is there. A PUT of what is_departing names is refused; with
    // none, nothing is departing.
    explicit DataHandler(
        storage::IDataSource::Ptr store,
        std::size_t max_decompressed_content_bytes = types::max_decompressed_content_size,
        Milliseconds retry_after_ms = default_retry_after_ms, IsHeldOff is_held_off = nullptr,
        std::size_t max_body_bytes = protocol_max_body_bytes, Handler read_into = nullptr,
        IsDeparting is_departing = nullptr);

    // Throws what the store throws, and std::bad_alloc if zlib runs out of
    // memory.
    void operator()(const http::Request& request, http::Response& response,
                    web::ConnectionInfo& connection) const;

    ~DataHandler() = default;
    DataHandler(DataHandler&&) noexcept = default;
    DataHandler& operator=(DataHandler&&) noexcept = default;

    DataHandler(const DataHandler&) = delete;
    DataHandler& operator=(const DataHandler&) = delete;

private:
    storage::IDataSource::Ptr m_store;
    std::size_t m_max_decompressed_content_bytes;
    Milliseconds m_retry_after_ms;
    IsHeldOff m_is_held_off;
    std::size_t m_max_body_bytes;
    Handler m_read_into;
    IsDeparting m_is_departing;
};

} // namespace api
