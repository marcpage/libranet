#pragma once

#include <cstddef>

#include "bundle/FileReader.hpp"
#include "http/Request.hpp"
#include "http/Response.hpp"
#include "storage/Arrivals.hpp"
#include "storage/IDataSource.hpp"
#include "web/ConnectionInfo.hpp"

namespace api {

// GET of /data/signed/{algorithm}/{hash}, which checks signed content (HttpApi
// §11.5). Called from several threads at once.
class SignedHandler {
public:
    // A request waits up to part_settings.part_wait_ms in all for the signed
    // content, and then its signer's key, when the store lacks them, and a
    // client answered 503 is told to ask again after
    // part_settings.retry_after_ms, rounded up to the second. arrivals must
    // outlive this. Throws std::invalid_argument for no store, or a negative
    // time.
    SignedHandler(storage::IDataSource::Ptr store, storage::Arrivals& arrivals,
                  std::size_t max_decompressed_content_bytes,
                  const bundle::FileReader::Settings& part_settings);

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
    storage::Arrivals* m_arrivals;
    std::size_t m_max_decompressed_content_bytes;
    bundle::FileReader::Settings m_part_settings;
};

} // namespace api
