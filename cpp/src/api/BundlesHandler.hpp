#pragma once

#include <cstddef>
#include <string>
#include <vector>

#include "app/OwnPages.hpp"
#include "app/PageChecks.hpp"
#include "bundle/PartWriter.hpp"
#include "http/Request.hpp"
#include "http/Response.hpp"
#include "storage/IDataSource.hpp"
#include "types/Constants.hpp"
#include "web/ConnectionInfo.hpp"

namespace api {

// POST of /data/bundles, which stores a bundle whose JSON a page of a trusted
// application wrote (HttpApi §12.3). Called from several threads at once.
// Mistaken: cppcheck loses the constructor in files `using` the class.
// cppcheck-suppress noConstructor
class BundlesHandler {
public:
    // As the Python node's is.
    static constexpr std::size_t default_max_body_bytes = 4 * types::Megabyte;

    // store takes each bundle, in an object of at most max_object_bytes. hosts
    // are those a page may ask at (network.config_hosts, §2.4). Throws as
    // bundle::PartWriter and app::PageChecks do.
    BundlesHandler(storage::IDataSource::Ptr store, std::size_t max_object_bytes,
                   app::OwnPages pages, std::vector<std::string> hosts);

    // Throws app::Registry::Unreadable, and what the store throws.
    void operator()(const http::Request& request, http::Response& response,
                    const web::ConnectionInfo& connection) const;

private:
    // As above.
    // cppcheck-suppress uninitMemberVarNoCtor
    bundle::PartWriter m_writer;
    app::PageChecks m_checks;
};

} // namespace api
