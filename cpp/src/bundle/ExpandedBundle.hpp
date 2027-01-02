#pragma once

#include <cstddef>
#include <optional>

#include "Bundle.hpp"
#include "Layers.hpp"
#include "Protection.hpp"
#include "Reader.hpp"
#include "types/Json.hpp"

namespace bundle {

// The directory bundle a new version is built from, kept expanded, so that the
// next version needs neither it nor its extensions read back.
class ExpandedBundle {
public:
    // The members that say where a bundle sits, here and in the other records
    // kept of backups: its Layering, which counts the other two.
    static constexpr auto layering_member = "layering";
    static constexpr auto layers_member = "layers";
    static constexpr auto extension_count_member = "extensions";
    // The path of the bundle, here and in those records.
    static constexpr auto bundle_member = "bundle";

    // Where a bundle sits among update layers (BundleSpecification §4).
    struct Layering {
        // The layers beneath it, newest first, down to the last bundle stored
        // whole. None for one that is itself whole.
        Bundle::CasPaths beneath;
        // The distinct extensions a reader follows from it, its own chunks and
        // the layers beneath it among them.
        std::size_t extension_count = 0;

        friend bool operator==(const Layering& left, const Layering& right);
        friend bool operator!=(const Layering& left, const Layering& right);
    };

    // Reads what to_json() writes, as the Python node does too, and passes
    // over any other member. Throws std::invalid_argument, showing no key, for
    // what is not that.
    [[nodiscard]] static ExpandedBundle from_json(const types::Json& value);
    // The bundle name names, with where it sits worked out from what it lists,
    // or none when the store lacks it or any of its extensions. Throws as
    // Reader::read_stored() does, and std::invalid_argument for what is not a
    // directory, as one protected is not when there are no credentials.
    [[nodiscard]] static std::optional<ExpandedBundle>
    read(const Reader& reader, const Reader::Name& name,
         const std::optional<Protection::Credentials>& credentials = std::nullopt);

    // No layering is where it sits not being known. Throws
    // std::invalid_argument for one of fewer extensions than layers.
    ExpandedBundle(Reader::Name name, Layers::Entries entries, std::optional<Layering> layering);

    [[nodiscard]] const Reader::Name& name() const noexcept;
    // With its extensions overlaid.
    [[nodiscard]] const Layers::Entries& entries() const noexcept;
    [[nodiscard]] const std::optional<Layering>& layering() const noexcept;
    // What a backup found changed since, in metadata alone, and did not
    // publish, as changes() gives it.
    [[nodiscard]] const Bundle::Entries& held_back() const noexcept;
    // In place of what was held back before.
    void hold_back(Bundle::Entries unpublished);
    // Every entry as last seen: entries(), with what is held back overlaid.
    [[nodiscard]] Bundle::Entries last_seen_entries() const;

    // Each entry of version that is new or differs, and none for each path
    // gone, as a layer over this bundle holds them (BundleSpecification §4.2).
    [[nodiscard]] Bundle::Entries changes(const Layers::Entries& version) const;
    // Whether version changes more than metadata: a path added or removed, or
    // another kind of entry, a file's parts, or a symlink's target
    // (BackupSpecification §3.3). A directory is there whether it has an entry
    // or only entries beneath it.
    [[nodiscard]] bool changes_content(const Layers::Entries& version) const;

    // It names a bundle stored encrypted with its key. Throws as
    // Bundle::File::to_json() does.
    [[nodiscard]] types::Json to_json() const;

private:
    Reader::Name m_name;
    Layers::Entries m_entries;
    std::optional<Layering> m_layering;
    Bundle::Entries m_held_back;
};

} // namespace bundle
