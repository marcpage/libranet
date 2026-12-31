#include "PathWalk.hpp"

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "Bundle.hpp"
#include "EntryPath.hpp"
#include "Layers.hpp"

using bundle::Bundle;
using bundle::EntryPath;
using bundle::Layers;
using bundle::PathWalk;
using std::get_if;
using std::holds_alternative;
using std::nullopt;
using std::optional;
using std::size_t;
using std::string;
using std::string_view;
using std::vector;

namespace {

using DeadEnd = PathWalk::DeadEnd;
using Entries = Layers::Entries;
using Unlisted = PathWalk::Unlisted;

constexpr char separator = '/';

// Whether entries has any beneath directory. A bundle need not list a
// directory that others are in (BundleSpecification §3.1).
bool leads_on(const Entries& entries, const string& directory) {
    const auto beneath = directory + separator;
    // Those beneath it are together, and none is before this, as no path has a
    // NUL.
    const auto first = entries.lower_bound(EntryPath::parse(beneath + '\x01'));

    return first != entries.end() && 0 == first->first.to_string().rfind(beneath, 0);
}

// One walk, and how far it has got.
class Walk {
public:
    // Each must outlive this.
    Walk(const Entries& entries, string_view path, Unlisted unlisted)
        : m_entries(&entries)
        , m_unlisted(unlisted) {
        _add(path);
    }

    [[nodiscard]] PathWalk::Result reached() {
        while (!m_pending.empty()) {
            const auto segment = m_pending.back();
            m_pending.pop_back();

            const auto dead_end = _follow(segment);

            if (dead_end) {
                return *dead_end;
            }
        }

        return m_reached;
    }

private:
    // As Linux's MAXSYMLINKS and PATH_MAX, so that no bundle can have a
    // request followed without end.
    static constexpr size_t max_links = 40;
    static constexpr size_t max_target_size = 4'096;

    const Entries* m_entries;
    Unlisted m_unlisted;
    vector<string_view> m_pending; // Segments, the next to follow last
    string m_reached;
    size_t m_links = 0;

    void _add(string_view path) {
        auto segment_start = path.rfind(separator);

        while (string_view::npos != segment_start) {
            m_pending.push_back(path.substr(segment_start + 1));
            path = path.substr(0, segment_start);
            segment_start = path.rfind(separator);
        }

        m_pending.push_back(path);
    }

    // Why segment leads nowhere, or none when it leads somewhere.
    [[nodiscard]] optional<DeadEnd> _follow(string_view segment) {
        if (segment.empty() || "." == segment) {
            return nullopt;
        }

        if (".." == segment) {
            return _climb();
        }

        const auto directory_size = m_reached.size();

        if (!m_reached.empty()) {
            m_reached += separator;
        }

        m_reached += segment;

        const auto entry = m_entries->find(EntryPath::parse(m_reached));

        if (entry == m_entries->end()) {
            return _follow_unlisted();
        }

        const auto* const link = get_if<Bundle::Symlink>(&entry->second);

        if (nullptr != link) {
            m_reached.resize(directory_size);
            return _follow_link(link->target());
        }

        if (!m_pending.empty() && holds_alternative<Bundle::File>(entry->second)) {
            return DeadEnd::BeneathFile;
        }

        return nullopt;
    }

    [[nodiscard]] optional<DeadEnd> _climb() {
        if (m_reached.empty()) {
            return DeadEnd::Outside;
        }

        const auto parent_end = m_reached.rfind(separator);

        m_reached.resize(string::npos == parent_end ? 0 : parent_end);
        return nullopt;
    }

    [[nodiscard]] optional<DeadEnd> _follow_unlisted() const {
        if (Unlisted::Directory == m_unlisted || leads_on(*m_entries, m_reached)) {
            return nullopt;
        }

        return DeadEnd::NotFound;
    }

    [[nodiscard]] optional<DeadEnd> _follow_link(const string& target) {
        ++m_links;

        if (m_links > max_links) {
            return DeadEnd::TooManyLinks;
        }

        if (target.size() > max_target_size) {
            return DeadEnd::TargetTooLong;
        }

        _add(target);
        return nullopt;
    }
};

} // namespace

namespace bundle {

PathWalk::Result PathWalk::follow(const Entries& entries, string_view path, Unlisted unlisted) {
    return Walk(entries, path, unlisted).reached();
}

} // namespace bundle
