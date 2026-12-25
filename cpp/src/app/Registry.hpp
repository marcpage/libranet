#pragma once

#include <map>
#include <optional>
#include <string>
#include <string_view>

#include "Shipped.hpp"
#include "storage/Identifier.hpp"

namespace app {

// The names the node serves applications at (HTTP API §13). A name is taken
// whatever its case.
class Registry {
public:
    struct Application {
        storage::Identifier bundle;
        // Never for config, which is neither trusted nor untrusted (§13.5).
        bool is_trusted = false;
    };

    // By name, in lower case.
    using Applications = std::map<std::string, Application>;

    // Where a path leads.
    struct Place {
        std::string name;
        Application application;
        // What follows the name, so empty for "/movie" and "/" for "/movie/".
        // For the root application, the whole path.
        std::string path;
    };

    // The root application, which has each path that names no other.
    static constexpr std::string_view root_name = "/";
    // The /config application (§2.3). It is registered, but its name is
    // reserved, so place_of() never gives it.
    static constexpr std::string_view config_name = "config";

    // Each is trusted but config. Throws std::invalid_argument for a name that
    // is not one path segment or "/", for any other reserved name (§2), and
    // for two names that differ only in case.
    explicit Registry(const Shipped::BundlesByName& bundles);

    [[nodiscard]] const Applications& applications() const noexcept;

    // For a path percent-decoded, as "/movie/index.html". Nothing for a path
    // whose first segment is a reserved name, or for one that names no
    // application when there is no root application.
    [[nodiscard]] std::optional<Place> place_of(std::string_view path) const;
    // As place_of(), but on /config's port (§2.3), which serves the /config
    // application alone, and never at /config/api or beneath it.
    [[nodiscard]] std::optional<Place> config_place_of(std::string_view path) const;

private:
    Applications m_applications;
};

} // namespace app
