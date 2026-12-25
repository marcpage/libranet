#pragma once

#include "app/OwnPages.hpp"
#include "http/Request.hpp"
#include "http/Response.hpp"
#include "web/ConnectionInfo.hpp"

namespace api {

// GET of /data/client, which tells one of the node's own pages whether its
// client is on this machine (HTTP API §2.4). Called from several threads at
// once.
class ClientHandler {
public:
    explicit ClientHandler(app::OwnPages pages);

    void operator()(const http::Request& request, http::Response& response,
                    const web::ConnectionInfo& connection) const;

private:
    app::OwnPages m_pages;
};

} // namespace api
