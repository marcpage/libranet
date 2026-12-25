#pragma once

#include "app/OwnPages.hpp"
#include "app/Registry.hpp"
#include "http/Request.hpp"
#include "http/Response.hpp"
#include "web/ConnectionInfo.hpp"

namespace api {

// GET of /data/applications, for the node's own pages (HTTP API §2.5, §13.4).
// Called from several threads at once.
class ApplicationsHandler {
public:
    // registry must outlive this.
    explicit ApplicationsHandler(const app::Registry& registry);

    void operator()(const http::Request& request, http::Response& response,
                    const web::ConnectionInfo& connection) const;

private:
    const app::Registry* m_registry;
    app::OwnPages m_pages;
};

} // namespace api
