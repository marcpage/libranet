#pragma once

#include <chrono>
#include <cstddef>

#include "http/Request.hpp"
#include "http/Response.hpp"
#include "storage/IDataSource.hpp"
#include "web/ConnectionInfo.hpp"

namespace api {

// GET of /data/signed/{algorithm}/{hash}, which checks signed content (HttpApi
// §11.5). Called from several threads at once.
// cppcheck-suppress noConstructor
class SignedHandler {
public:
    using Milliseconds = std::chrono::milliseconds;

    // Content may decompress to max_decompressed_content_bytes, and a client answered 503 is
    // told to ask again after retry_after_ms, rounded up to the second. Throws
    // std::invalid_argument for no store, or a negative retry_after_ms.
    SignedHandler(storage::IDataSource::Ptr store, std::size_t max_decompressed_content_bytes,
                  Milliseconds retry_after_ms);

    // Throws what the store throws, and std::bad_alloc if zlib runs out of
    // memory.
    void operator()(const http::Request& request, http::Response& response,
                    const web::ConnectionInfo& connection) const;

    ~SignedHandler() = default;
    SignedHandler(SignedHandler&&) noexcept = default;
    SignedHandler& operator=(SignedHandler&&) noexcept = default;

    SignedHandler(const SignedHandler&) = delete;
    SignedHandler& operator=(const SignedHandler&) = delete;

private:
    storage::IDataSource::Ptr m_store;
    // Mistaken: cppcheck loses the constructor in files `using` the class.
    // cppcheck-suppress uninitMemberVarNoCtor
    std::size_t m_max_decompressed_content_bytes;
    Milliseconds m_retry_after_ms;
};

} // namespace api
