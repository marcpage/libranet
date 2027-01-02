#pragma once

#include <string>
#include <vector>

#include "app/OwnPages.hpp"
#include "app/PageChecks.hpp"
#include "app/Store.hpp"
#include "http/Request.hpp"
#include "http/Response.hpp"
#include "web/ConnectionInfo.hpp"

namespace api {

// GET of /data/store/{application}, and GET, PUT, and DELETE of
// /data/store/{application}/{key} (HttpApi §13.3), for that application's own
// pages (§2.5). Called from several threads at once.
class StoreHandler {
public:
    // store must outlive this. hosts are those a change may be asked for at
    // (network.config_hosts, §2.4). Throws as app::PageChecks does.
    StoreHandler(app::Store& store, app::OwnPages pages, std::vector<std::string> hosts);

    void operator()(const http::Request& request, http::Response& response,
                    const web::ConnectionInfo& connection) const;

private:
    app::Store* m_store;
    app::PageChecks m_checks;
};

} // namespace api
