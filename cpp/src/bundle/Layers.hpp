#pragma once

#include <cstddef>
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

    // As many as the Python node follows. A directory may reach more, as one
    // updated for years does if each version extends the last, and is refused
    // too, since the work a bundle can ask for must have a bound.
    static constexpr std::size_t max_extensions = 1024;

    // Throws std::invalid_argument for an extension that is not a directory
    // bundle, and for more than max_extensions, counting each once.
    [[nodiscard]] static Layers resolve(const Bundle::Directory& top, const Load& load);

    // entries without the paths they hide.
    [[nodiscard]] static Entries visible(const Bundle::Entries& entries);
    // entries, which hide no path. Throws std::invalid_argument, naming them
    // as what, when they hide one.
    [[nodiscard]] static Entries all_visible(const Bundle::Entries& entries,
                                             const std::string& what);

    // The first of entries that may be beneath directory, the root being
    // empty. Those that are come together, from there on.
    [[nodiscard]] static Entries::const_iterator first_beneath(const Entries& entries,
                                                               const std::string& directory);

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
