#pragma once

#include <string>

namespace protocol {

// A backup job to forget. What it stored is kept.
struct JobRemoved {
    static constexpr auto name = "backup.job_removed";

    // A plain struct, but for its conversion to text, which makes the check
    // take it for a class.
    // NOLINTBEGIN(*-non-private-member-variables-in-classes)
    std::string job_id; // As BackupRequest::job_id() gives it
    // NOLINTEND(*-non-private-member-variables-in-classes)

    explicit operator std::string() const;
};

inline JobRemoved::operator std::string() const {
    return "removal of backup job " + job_id;
}

} // namespace protocol
