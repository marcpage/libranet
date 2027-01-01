#include "Layers.hpp"

#include <cstddef>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <variant>

#include "Bundle.hpp"
#include "EntryPath.hpp"

using bundle::Bundle;
using bundle::EntryPath;
using bundle::Layers;
using std::get_if;
using std::invalid_argument;
using std::set;
using std::size_t;
using std::string;
using std::to_string;

namespace {

// The algorithm and hash path starts with, without the key that may follow
// them (BundleSpecification §7), which no error may show.
string without_key(const string& path) {
    const auto algorithm_end = path.find('/');

    return string::npos == algorithm_end ? path
                                         : path.substr(0, path.find('/', algorithm_end + 1));
}

// Overlays bundles from the highest layer down, so that the first entry found
// for a path is the one that holds. An extension's own extensions all come
// before the next extension, so one met again has nothing to add.
class Overlay {
public:
    // Adds directory beneath the layers already added, its extensions next.
    void add(const Bundle::Directory& directory) {
        m_entries.insert(directory.entries.begin(), directory.entries.end());
        m_pending.insert(m_pending.end(), directory.extensions.rbegin(),
                         directory.extensions.rend());
    }

    // Adds every extension reached. The paths load has no bundle for come
    // back.
    [[nodiscard]] Bundle::CasPaths add_extensions(const Layers::Load& load) {
        Bundle::CasPaths missing;

        while (!m_pending.empty()) {
            const auto path = std::move(m_pending.back());
            m_pending.pop_back();

            if (!_is_new(path)) {
                continue;
            }

            const auto extension = load(path);

            if (!extension) {
                missing.push_back(path);
                continue;
            }

            const auto* directory = get_if<Bundle::Directory>(&extension->contents());

            if (nullptr == directory) {
                throw invalid_argument("An extension must be a directory bundle: "
                                       + without_key(path));
            }

            add(*directory);
        }

        return missing;
    }

    // Without the paths that are hidden.
    [[nodiscard]] Layers::Entries visible() const {
        return Layers::visible(m_entries);
    }

private:
    Bundle::Entries m_entries;
    // The next to read is last.
    Bundle::CasPaths m_pending;
    set<string> m_met;

    // Whether path was not met before. Throws invalid_argument when it is one
    // more than may be read.
    [[nodiscard]] bool _is_new(const string& path) {
        const auto is_new = m_met.insert(path).second;

        if (m_met.size() > Layers::max_extensions) {
            throw invalid_argument("A directory must not reach more than "
                                   + to_string(Layers::max_extensions) + " extensions");
        }

        return is_new;
    }
};

} // namespace

namespace bundle {

Layers Layers::resolve(const Bundle::Directory& top, const Load& load) {
    Overlay overlay;
    overlay.add(top);

    auto missing = overlay.add_extensions(load);
    auto entries = missing.empty() ? overlay.visible() : Entries();

    return {std::move(entries), std::move(missing)};
}

Layers::Entries Layers::visible(const Bundle::Entries& entries) {
    Entries shown;

    for (const auto& [path, entry] : entries) {
        if (entry) {
            shown.emplace_hint(shown.end(), path, *entry);
        }
    }

    return shown;
}

Layers::Entries Layers::all_visible(const Bundle::Entries& entries, const string& what) {
    for (const auto& [path, entry] : entries) {
        if (!entry) {
            throw invalid_argument(what + " must not hide a path: " + path.to_string());
        }
    }

    return visible(entries);
}

Layers::Entries::const_iterator Layers::first_beneath(const Entries& entries,
                                                      const string& directory) {
    if (directory.empty()) {
        return entries.begin();
    }

    // None beneath it is before "\x01", as no path has a NUL.
    return entries.lower_bound(EntryPath::parse(directory + "/\x01"));
}

const Layers::Entries& Layers::entries() const noexcept {
    return m_entries;
}

const Bundle::CasPaths& Layers::missing() const noexcept {
    return m_missing;
}

Layers::Layers(Entries entries, Bundle::CasPaths missing)
    : m_entries(std::move(entries))
    , m_missing(std::move(missing)) {}

} // namespace bundle
