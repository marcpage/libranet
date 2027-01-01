#pragma once

#include <chrono>
#include <optional>
#include <string>
#include <string_view>

#include "LocalPath.hpp"
#include "types/Json.hpp"

namespace protocol {

// {"directory": "<path>", "interval_seconds": <seconds>}: a folder for the
// node to keep backed up, and how often to look at it for changes. Posted as
// it is, to ask for the job.
class BackupRequest {
public:
    static constexpr auto name = "backup.job_configured";

    using Milliseconds = std::chrono::milliseconds;

    // As long as a setting's duration may be: short enough that no clock
    // overflows reaching it.
    static constexpr Milliseconds max_interval_ms = std::chrono::seconds(1'000'000'000);

    // Throws std::invalid_argument, saying why, for text that is not a JSON
    // object whose "directory" LocalPath takes, and whose "interval_seconds",
    // which may be left out or null, the constructor takes.
    [[nodiscard]] static BackupRequest parse(std::string_view text);
    // As parse() does, of JSON already parsed.
    [[nodiscard]] static BackupRequest from_json(const types::Json& json);

    // Throws std::invalid_argument for an interval that is not more than zero,
    // or is longer than max_interval_ms.
    explicit BackupRequest(LocalPath directory,
                           std::optional<Milliseconds> interval_ms = std::nullopt);

    [[nodiscard]] const LocalPath& directory() const noexcept;
    // Nothing leaves it to backup.interval_seconds.
    [[nodiscard]] const std::optional<Milliseconds>& interval_ms() const noexcept;
    // From the folder alone, so that asking for a folder again changes its job
    // rather than making another.
    [[nodiscard]] std::string job_id() const;
    // {"directory":"<path>","interval_seconds":<seconds or null>,"job_id":"<id>"}
    [[nodiscard]] types::Json to_json() const;
    [[nodiscard]] std::string to_string() const;

    // For the log.
    explicit operator std::string() const;

private:
    LocalPath m_directory;
    std::optional<Milliseconds> m_interval_ms;
};

} // namespace protocol
