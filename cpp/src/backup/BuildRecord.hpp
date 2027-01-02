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
    // What is at a record's path cannot be read, or is no record, so it must
    // not be replaced.
    class Unreadable : public std::runtime_error {
    public:
        using std::runtime_error::runtime_error;
    };

    // {name}.bundle, beside directory. None for the root.
    [[nodiscard]] static std::optional<std::filesystem::path>
    file_beside(const std::filesystem::path& directory);

    // Reads what to_json() gives, or what an earlier Python node wrote,
    // without the entries. Throws std::invalid_argument for neither.
    [[nodiscard]] static BuildRecord parse(std::string_view text);
    // None when nothing is at file. Throws Unreadable.
    [[nodiscard]] static std::optional<BuildRecord> load(const std::filesystem::path& file);

    BuildRecord(bundle::ExpandedBundle expanded, bool is_protected);

    [[nodiscard]] const bundle::Reader::Name& name() const noexcept;
    // None for a record an earlier Python node wrote, which
    // ExpandedBundle::read() expands.
    [[nodiscard]] const std::optional<bundle::ExpandedBundle>& expanded() const noexcept;
    // Whether with a password. False, as it is not known, when expanded() is
    // none.
    [[nodiscard]] bool is_protected() const noexcept;

    // Throws as ExpandedBundle::to_json() does.
    [[nodiscard]] types::Json to_json() const;
    // Replaces whatever is at file, which load() must have been able to use.
    // Only its owner may read it, since it shows what a password protects.
    // Throws std::runtime_error when it cannot be written, and as to_json()
    // does.
    void save(const std::filesystem::path& file) const;

private:
    bundle::Reader::Name m_name;
    std::optional<bundle::ExpandedBundle> m_expanded;
    bool m_is_protected = false;

    explicit BuildRecord(bundle::Reader::Name name);
};

} // namespace backup
