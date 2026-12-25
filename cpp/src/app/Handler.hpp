#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "Registry.hpp"
#include "bundle/FileReader.hpp"
#include "bundle/Layers.hpp"
#include "bundle/Reader.hpp"
#include "http/Request.hpp"
#include "http/Response.hpp"
#include "storage/Arrivals.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"
#include "web/BundlePaths.hpp"
#include "web/ConnectionInfo.hpp"

namespace app {

// GET and HEAD of the applications' files, at the paths registry serves them
// at (HTTP API §13, §14). Called from several threads at once.
// cppcheck-suppress noConstructor
class Handler {
public:
    // Each port serves applications of its own (HTTP API §2.3).
    enum class Serves : std::uint8_t {
        Applications, // Registry::place_of()'s, on the main port
        Config,       // Registry::config_place_of()'s, on /config's
    };

    // registry must outlive this. The rest is as web::BundlePaths takes it.
    Handler(const Registry& registry, storage::IDataSource::Ptr store, storage::Arrivals& arrivals,
            bundle::Reader::Limits limits, const bundle::FileReader::Settings& parts,
            Serves serves = Serves::Applications);

    // Throws what the store throws, and std::bad_alloc if zlib runs out of
    // memory.
    void operator()(const http::Request& request, http::Response& response,
                    web::ConnectionInfo& connection);

    ~Handler() = default;

    Handler(const Handler&) = delete;
    Handler& operator=(const Handler&) = delete;
    Handler(Handler&&) = delete;
    Handler& operator=(Handler&&) = delete;

private:
    // What a request asks for.
    struct Target {
        storage::Identifier bundle;
        std::string root; // The path its application is served at, as "/movie/"
        std::string path; // In the bundle, and never empty
        // When it stops waiting for what is lacked
        web::BundlePaths::Clock::time_point deadline;
    };

    const Registry* m_registry;
    web::BundlePaths m_paths;
    Serves m_serves;

    [[nodiscard]] std::optional<Registry::Place> _place_of(std::string_view path) const;
    [[nodiscard]] std::optional<Target> _target_of(const http::Request& request,
                                                   http::Response& response) const;
    void _answer(const Target& target, const http::Request& request, http::Response& response,
                 web::ConnectionInfo& connection);
    void _answer_entry(const bundle::Layers::Entries& entries, const Target& target,
                       const http::Request& request, http::Response& response,
                       web::ConnectionInfo& connection) const;
};

} // namespace app
