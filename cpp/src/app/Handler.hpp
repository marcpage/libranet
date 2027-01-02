#pragma once

#include <cstdint>

#include "Registry.hpp"
#include "bundle/FileReader.hpp"
#include "bundle/Reader.hpp"
#include "http/Request.hpp"
#include "http/Response.hpp"
#include "storage/Arrivals.hpp"
#include "storage/IDataSource.hpp"
#include "web/BundlePaths.hpp"
#include "web/ConnectionInfo.hpp"

namespace app {

// GET and HEAD of the applications' files, at the paths registry serves them
// at (HttpApi §13, §14), an untrusted one's in a sandbox (§13.5). Called from
// several threads at once.
// cppcheck-suppress noConstructor
class Handler {
public:
    // Each port serves applications of its own (HttpApi §2.3).
    enum class Serves : std::uint8_t {
        Applications, // Registry::place_of()'s, on the main port
        Config,       // Registry::config_place_of()'s, on /config's
    };

    // registry must outlive this. The rest is as web::BundlePaths takes it.
    Handler(const Registry& registry, storage::IDataSource::Ptr store, storage::Arrivals& arrivals,
            bundle::Reader::Limits limits, const bundle::FileReader::Settings& part_settings,
            Serves serves = Serves::Applications);

    // Answers 500 when the store throws, or zlib runs out of memory.
    void operator()(const http::Request& request, http::Response& response,
                    web::ConnectionInfo& connection);

    ~Handler() = default;

    Handler(const Handler&) = delete;
    Handler& operator=(const Handler&) = delete;
    Handler(Handler&&) = delete;
    Handler& operator=(Handler&&) = delete;

private:
    const Registry* m_registry;
    web::BundlePaths m_paths;
    Serves m_serves;
};

} // namespace app
