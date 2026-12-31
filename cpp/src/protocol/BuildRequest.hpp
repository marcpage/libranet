#pragma once

#include <optional>
#include <string>
#include <string_view>

#include "LocalPath.hpp"

namespace protocol {

// {"directory": "<path>", "password": "<password>"}: a directory to make a
// bundle of, and the password to protect it with, if any. Whether the
// directory is there is for the build to find.
class BuildRequest {
public:
    static constexpr auto name = "backup.build_requested";

    // The password may be left out, or null, for none. Throws
    // std::invalid_argument, saying why but never giving the password, for
    // text that is not such an object in UTF-8, or whose "directory"
    // LocalPath::parse() or the constructor refuses.
    [[nodiscard]] static BuildRequest parse(std::string_view text);

    // Throws std::invalid_argument for the root, which has nothing beside it
    // to record the build in, and for an empty password.
    explicit BuildRequest(LocalPath directory, std::optional<std::string> password = std::nullopt);

    // From the directory alone, so that asking for it again, with a password
    // or without, is the same build.
    [[nodiscard]] std::string build_id() const;
    [[nodiscard]] const LocalPath& directory() const noexcept;
    [[nodiscard]] const std::optional<std::string>& password() const noexcept;

    // For the log: says only whether there is a password.
    explicit operator std::string() const;

private:
    LocalPath m_directory;
    std::optional<std::string> m_password;
};

} // namespace protocol
