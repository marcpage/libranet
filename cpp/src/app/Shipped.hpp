#pragma once

#include <map>
#include <string>

#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"

namespace app {

// The applications every node ships, built into this one from applications/.
// Each has the content id a Python node of the same version gives it.
class Shipped {
public:
    using BundlesByName = std::map<std::string, storage::Identifier>;

    Shipped();

    // By the name each is served at, as "movie", or "/" for the root
    // application (HttpApi §13).
    [[nodiscard]] const BundlesByName& bundles() const noexcept;
    // Every application's bundle and files' parts, and those of the Chaos
    // page, which bundles() does not name.
    [[nodiscard]] const storage::IDataSource::Ptr& source() const noexcept;

private:
    // Contents by path beneath applications/, as "movie/index.html".
    using Files = std::map<std::string, std::string>;

    storage::IDataSource::Ptr m_source;
    BundlesByName m_bundles;

    // Defined in the source file the build makes.
    [[nodiscard]] static Files _built_in();
};

} // namespace app
