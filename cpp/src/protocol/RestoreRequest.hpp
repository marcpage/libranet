#pragma once

#include <string>
#include <string_view>

#include "LocalPath.hpp"
#include "OnConflict.hpp"
#include "storage/Identifier.hpp"

namespace protocol {

// {"bundle", "directory", "on_conflict"}: a bundle to restore, the directory
// to restore it into, and whether it may overwrite what is there
// (BackupSpecification §5). Posted as it is, to ask for the restore.
// Mistaken: cppcheck loses the constructor in files `using` the class.
// cppcheck-suppress noConstructor
class RestoreRequest {
public:
    static constexpr auto name = "backup.restore_requested";

    // "on_conflict" may be left out, to refuse. Throws std::invalid_argument,
    // saying why, for text that is not such an object in UTF-8, or whose
    // members cannot be used.
    [[nodiscard]] static RestoreRequest parse(std::string_view text);

    RestoreRequest(storage::Identifier bundle,
                   LocalPath directory,
                   OnConflict::Behavior on_conflict);

    [[nodiscard]] const storage::Identifier& bundle() const noexcept;
    [[nodiscard]] const LocalPath& directory() const noexcept;
    [[nodiscard]] OnConflict::Behavior on_conflict() const noexcept;
    // The bundle and the directory alone decide it, so that asking again for
    // a restore names the same one.
    [[nodiscard]] std::string restore_id() const;

    explicit operator std::string() const;

private:
    storage::Identifier m_bundle;
    LocalPath m_directory;
    // cppcheck-suppress uninitMemberVarNoCtor
    OnConflict::Behavior m_on_conflict;
};

} // namespace protocol
