#pragma once

#include <chrono>
#include <optional>
#include <string>
#include <string_view>

#include "LocalPath.hpp"
#include "types/Json.hpp"
#include "types/SharedSettings.hpp"

namespace protocol {

// {"directory": "<path>", "interval_seconds": <seconds>}: a folder for the
// node to keep backed up, and how often to look at it for changes. Posted as
// it is, to ask for the job.
class BackupRequest {
public:
    static constexpr auto name = "backup.job_configured";

    using Milliseconds = std::chrono::milliseconds;

    static constexpr Milliseconds max_interval_ms = types::longest_duration;

    // "interval_seconds" may be left out or null. Throws
    // std::invalid_argument, saying why, for text that is no such JSON object,
    // or a member that LocalPath or the constructor refuses.
    [[nodiscard]] static BackupRequest parse(std::string_view text);
    // As parse() does.
    [[nodiscard]] static BackupRequest from_json(const types::Json& json);

    // Throws std::invalid_argument for an interval that is not more than zero,
    // or is longer than max_interval_ms.
    explicit BackupRequest(LocalPath directory,
                           std::optional<Milliseconds> interval_ms = std::nullopt);

    [[nodiscard]] const LocalPath& directory() const noexcept;
    // None leaves it to backup.interval_seconds.
    [[nodiscard]] const std::optional<Milliseconds>& interval_ms() const noexcept;
    // From the folder alone, so that asking for it again changes its job.
    [[nodiscard]] std::string job_id() const;
    // With job_id() as its "job_id" too.
    [[nodiscard]] types::Json to_json() const;
    [[nodiscard]] std::string to_string() const;

    explicit operator std::string() const;

private:
    LocalPath m_directory;
    std::optional<Milliseconds> m_interval_ms;
};

} // namespace protocol
