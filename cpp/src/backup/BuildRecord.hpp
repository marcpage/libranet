#pragma once

#include <filesystem>
#include <optional>
#include <stdexcept>
#include <string_view>

#include "bundle/ExpandedBundle.hpp"
#include "bundle/Reader.hpp"
#include "types/Json.hpp"

namespace backup {

// The bundle a folder was last built as, or restored from, kept in a file
// beside the folder, so that the next build makes that bundle's next version.
class BuildRecord {
public:
    // What is where a record goes cannot be read, or is not one, so it must
    // not be replaced.
    class Unreadable : public std::runtime_error {
    public:
        using std::runtime_error::runtime_error;
    };

    // Where the record of directory goes: {name}.bundle beside it. None for
    // the root, which has nothing beside it.
    [[nodiscard]] static std::optional<std::filesystem::path>
    file_beside(const std::filesystem::path& directory);

    // Reads what to_json() gives, as the Python node writes it too, or what an
    // earlier Python node wrote, without the entries. Throws
    // std::invalid_argument for what is neither.
    [[nodiscard]] static BuildRecord parse(std::string_view text);
    // None when nothing is at file. Throws Unreadable.
    [[nodiscard]] static std::optional<BuildRecord> load(const std::filesystem::path& file);

    BuildRecord(bundle::ExpandedBundle expanded, bool is_protected);

    [[nodiscard]] const bundle::Reader::Name& name() const noexcept;
    // None for a record an earlier Python node wrote, whose bundle
    // ExpandedBundle::read() expands.
    [[nodiscard]] const std::optional<bundle::ExpandedBundle>& expanded() const noexcept;
    // Whether with a password. Not known, and so false, when expanded() is
    // none.
    [[nodiscard]] bool is_protected() const noexcept;

    // Without where the bundle sits when expanded() is none. Throws as
    // ExpandedBundle::to_json() does.
    [[nodiscard]] types::Json to_json() const;
    // Replaces whatever is at file, which load() must have been able to use,
    // with one only its owner may read, since it shows what a password
    // protects. Throws std::runtime_error when it cannot be written, and as
    // to_json() does.
    void save(const std::filesystem::path& file) const;

private:
    bundle::Reader::Name m_name;
    std::optional<bundle::ExpandedBundle> m_expanded;
    bool m_is_protected = false;

    explicit BuildRecord(bundle::Reader::Name name);
};

} // namespace backup
