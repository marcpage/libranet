#pragma once

#include <memory>
#include <optional>
#include <string>

#include "bundle/Bundle.hpp"
#include "bundle/FileReader.hpp"
#include "bundle/Layers.hpp"
#include "bundle/Reader.hpp"
#include "http/ByteRange.hpp"
#include "http/Request.hpp"
#include "http/Response.hpp"
#include "storage/Arrivals.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"
#include "web/ConnectionInfo.hpp"

namespace api {

// GET and HEAD of /data/{algorithm}/{hash}/{path}, which read into a bundle
// (HttpApi §12.1). Called from several threads at once.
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
    using Clock = storage::Arrivals::Clock;

    // What a request asks for.
    struct Target {
        storage::Identifier bundle;
        std::string path; // Empty for the bundle's root
        bool is_http_head_request = false;
        Clock::time_point deadline; // When it stops waiting for what is lacked
        // The fields of these names, as sent
        std::optional<std::string> range;
        std::optional<std::string> if_range;
    };

    storage::IDataSource::Ptr m_store;
    storage::Arrivals* m_arrivals;
    bundle::FileReader::Settings m_parts;
    bundle::Reader m_reader;

    void _answer(const http::Request& request, http::Response& response,
                 web::ConnectionInfo& connection);
    [[nodiscard]] std::optional<Target> _target_of(const http::Request& request,
                                                   http::Response& response) const;
    [[nodiscard]] bundle::Reader::ContentsPtr _await_contents(const Target& target);
    [[nodiscard]] bool _await(const bundle::Reader::Missing& missing, Clock::time_point deadline);
    void _answer_contents(const bundle::Reader::Contents& contents, const Target& target,
                          http::Response& response, web::ConnectionInfo& connection);
    void _answer_entry(const bundle::Layers::Entries& entries, const Target& target,
                       http::Response& response, web::ConnectionInfo& connection);
    void _answer_file(const bundle::Bundle::File& file, const Target& target,
                      http::Response& response, web::ConnectionInfo& connection);
    [[nodiscard]] static std::optional<http::ByteRange> _range_of(
        const bundle::Bundle::File& file, const std::optional<std::string>& entity_tag,
        const Target& target);
    [[nodiscard]] std::unique_ptr<bundle::FileReader> _open(
        const bundle::Bundle::File& file, const std::optional<http::ByteRange>& range,
        const Target& target, http::Response& response) const;
};

} // namespace api
