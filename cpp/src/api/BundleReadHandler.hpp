#pragma once

#include <optional>
#include <string>

#include "bundle/FileReader.hpp"
#include "bundle/Layers.hpp"
#include "bundle/Reader.hpp"
#include "http/Request.hpp"
#include "http/Response.hpp"
#include "storage/Arrivals.hpp"
#include "storage/IDataSource.hpp"
#include "web/BundlePaths.hpp"
#include "web/ConnectionInfo.hpp"

namespace api {

// GET and HEAD of /data/{algorithm}/{hash}/{path}, which read into a bundle,
// and of /data/{algorithm}/{hash}/{cipher}/{key}/{path}, which read into one
// stored encrypted (HttpApi §12.1). Called from several threads at once.
class BundleReadHandler {
public:
    // A request waits up to parts.part_wait_ms in all for what the store lacks
    // of the bundle, its extensions, and its file's first part, and a client
    // answered 503 is told to ask again after parts.retry_after_ms. arrivals
    // must outlive this, and each body it gives a connection to send. Throws
    // std::invalid_argument for no store, a limit of zero, or a negative time.
    BundleReadHandler(storage::IDataSource::Ptr store, storage::Arrivals& arrivals,
                      bundle::Reader::Limits limits, const bundle::FileReader::Settings& parts);

    // Throws what the store throws, and std::bad_alloc if zlib runs out of
    // memory.
    void operator()(const http::Request& request, http::Response& response,
                    web::ConnectionInfo& connection);

    ~BundleReadHandler() = default;

    BundleReadHandler(const BundleReadHandler&) = delete;
    BundleReadHandler& operator=(const BundleReadHandler&) = delete;
    BundleReadHandler(BundleReadHandler&&) = delete;
    BundleReadHandler& operator=(BundleReadHandler&&) = delete;

private:
    // What a request asks for.
    struct Target {
        bundle::Reader::Name bundle;
        std::string path; // Empty for the bundle's root
        // When it stops waiting for what is lacked
        web::BundlePaths::Clock::time_point deadline;
    };

    web::BundlePaths m_paths;

    void _answer(const http::Request& request, http::Response& response,
                 web::ConnectionInfo& connection);
    [[nodiscard]] std::optional<Target> _target_of(const http::Request& request,
                                                   http::Response& response) const;
    void _answer_contents(const bundle::Reader::Contents& contents, const Target& target,
                          const http::Request& request, http::Response& response,
                          web::ConnectionInfo& connection) const;
    void _answer_entry(const bundle::Layers::Entries& entries, const Target& target,
                       const http::Request& request, http::Response& response,
                       web::ConnectionInfo& connection) const;
};

} // namespace api
