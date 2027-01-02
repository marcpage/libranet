#pragma once

#include <string_view>

#include "app/Registry.hpp"
#include "http/Request.hpp"
#include "http/Response.hpp"
#include "web/ConnectionInfo.hpp"

namespace config {

// The applications the node serves (HttpApi §13.5). GET lists them, and POST
// of {"name", "bundle"} registers one. At one's own path, PATCH of {"trusted":
// true} or false trusts it or not, and DELETE removes it.
class ApplicationsHandler {
public:
    static constexpr std::string_view path = "/config/api/applications";
    // An application's own path, for a person to read. Its name is
    // percent-encoded as one segment, so the root application's is %2F.
    static constexpr std::string_view application_path = "/config/api/applications/{name}";

    // registry must outlive this.
    explicit ApplicationsHandler(app::Registry& registry);

    // Throws std::runtime_error when the registry cannot be written.
    void operator()(const http::Request& request, http::Response& response,
                    const web::ConnectionInfo& connection) const;

private:
    app::Registry* m_registry;
};

} // namespace config
