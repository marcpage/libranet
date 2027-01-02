#pragma once

#include <cstddef>
#include <optional>

#include "Bundle.hpp"
#include "Layers.hpp"
#include "Protection.hpp"
#include "Reader.hpp"
#include "types/Json.hpp"

namespace bundle {

// A directory bundle with its extensions overlaid, kept so that the next
// version can be built without reading any of them back.
class ExpandedBundle {
public:
    // The members of this record, and of the others kept of backups.
    static constexpr auto layering_member = "layering";
    static constexpr auto layers_member = "layers";
    static constexpr auto extension_count_member = "extensions";
    static constexpr auto bundle_member = "bundle";

    // Where a bundle sits among update layers (BundleSpecification §4).
    struct Layering {
        // The layers beneath it, newest first, down to the last bundle stored
        // whole. Empty for one that is itself whole.
        Bundle::CasPaths beneath;
        // The distinct extensions a reader follows from it: its own chunks,
        // and the layers beneath it, too.
        std::size_t extension_count = 0;

        friend bool operator==(const Layering& left, const Layering& right);
        friend bool operator!=(const Layering& left, const Layering& right);
    };

    // Reads what to_json() writes, and passes over any other member. Throws
    // std::invalid_argument, showing no key, for what is not that.
    [[nodiscard]] static ExpandedBundle from_json(const types::Json& value);
    // None when the store lacks the bundle or any of its extensions. Throws as
    // Reader::read_stored() does, and std::invalid_argument for what is not a
    // directory, or needs credentials that are not given.
    [[nodiscard]] static std::optional<ExpandedBundle>
    read(const Reader& reader, const Reader::Name& name,
         const std::optional<Protection::Credentials>& credentials = std::nullopt);

    // layering is none when not known. Throws std::invalid_argument for one of
    // fewer extensions than layers.
    ExpandedBundle(Reader::Name name, Layers::Entries entries, std::optional<Layering> layering);

    [[nodiscard]] const Reader::Name& name() const noexcept;
    [[nodiscard]] const Layers::Entries& entries() const noexcept;
    [[nodiscard]] const std::optional<Layering>& layering() const noexcept;
    // Changes to metadata alone that a backup found and did not publish, as
    // changes() gives them.
    [[nodiscard]] const Bundle::Entries& held_back() const noexcept;
    void hold_back(Bundle::Entries unpublished);
    // entries(), with what is held back overlaid.
    [[nodiscard]] Bundle::Entries last_seen_entries() const;

    // The entries of a layer over this bundle that makes it version: each that
    // is new or differs, and none for each path gone (BundleSpecification
    // §4.2).
    [[nodiscard]] Bundle::Entries changes(const Layers::Entries& version) const;
    // Whether version changes more than metadata: which paths there are, a
    // kind of entry, a file's parts, or a symlink's target
    // (BackupSpecification §3.3).
    [[nodiscard]] bool changes_content(const Layers::Entries& version) const;

    // Holds the key of a bundle stored encrypted. Throws as
    // Bundle::File::to_json() does.
    [[nodiscard]] types::Json to_json() const;

private:
    Reader::Name m_name;
    Layers::Entries m_entries;
    std::optional<Layering> m_layering;
    Bundle::Entries m_held_back;
};

} // namespace bundle
