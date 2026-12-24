#pragma once

#include <functional>
#include <map>
#include <optional>
#include <string>

#include "Bundle.hpp"
#include "EntryPath.hpp"

namespace bundle {

// A directory bundle with its extensions overlaid (BundleSpecification §4).
class Layers {
public:
    using Entries = std::map<EntryPath, Bundle::Entry>;
    // The bundle a path among a directory's extensions names, or none when it
    // is not held. What it throws, resolve() lets through.
    using Load = std::function<std::optional<Bundle>(const std::string& path)>;

    // Throws std::invalid_argument for an extension that is not a directory
    // bundle, and for more than 1024 extensions, counting each once.
    [[nodiscard]] static Layers resolve(const Bundle::Directory& top, const Load& load);

    // Empty while any extension is missing.
    [[nodiscard]] const Entries& entries() const noexcept;
    // Each extension load had none for, once, as its path is written. More may
    // be found beneath them once they are held.
    [[nodiscard]] const Bundle::CasPaths& missing() const noexcept;

private:
    Entries m_entries;
    Bundle::CasPaths m_missing;

    Layers(Entries entries, Bundle::CasPaths missing);
};

} // namespace bundle
