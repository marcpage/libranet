#pragma once

#include <optional>
#include <string>
#include <string_view>

#include "LocalPath.hpp"
#include "OnConflict.hpp"
#include "storage/Identifier.hpp"

namespace protocol {

// {"bundle", "archive", "on_conflict", "password"}: a bundle to write, with
// all it needs, into a content archive on this machine. Posted as it is, to
// ask for the export.
// Mistaken: cppcheck loses the constructor in files `using` the class.
// cppcheck-suppress noConstructor
class ExportRequest {
public:
    static constexpr auto name = "backup.export_requested";

    // "on_conflict" may be left out, to refuse, and "password" left out or
    // null, for none. Throws std::invalid_argument, saying why but never
    // giving the password, for text that is not such an object in UTF-8, or
    // whose members cannot be used.
    [[nodiscard]] static ExportRequest parse(std::string_view text);

    // Throws std::invalid_argument for the root as the archive, and for an
    // empty password.
    ExportRequest(storage::Identifier bundle,
                  LocalPath archive,
                  OnConflict::Behavior on_conflict,
                  std::optional<std::string> password = std::nullopt);

    [[nodiscard]] const storage::Identifier& bundle() const noexcept;
    [[nodiscard]] const LocalPath& archive() const noexcept;
    // What to do about a file already where the archive goes.
    [[nodiscard]] OnConflict::Behavior on_conflict() const noexcept;
    // What opens the bundle, if it is protected.
    [[nodiscard]] const std::optional<std::string>& password() const noexcept;
    // What the export is known by, from its bundle and archive alone.
    [[nodiscard]] std::string export_id() const;

    // For the log: says only whether there is a password.
    explicit operator std::string() const;

private:
    storage::Identifier m_bundle;
    LocalPath m_archive;
    // cppcheck-suppress uninitMemberVarNoCtor
    OnConflict::Behavior m_on_conflict;
    std::optional<std::string> m_password;
};

} // namespace protocol
