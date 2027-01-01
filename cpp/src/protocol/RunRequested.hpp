#pragma once

#include <string>

namespace protocol {

// A backup job whose folder is to be looked at now, not when it is next due.
struct RunRequested {
    static constexpr auto name = "backup.run_requested";

    // A plain struct, but for its conversion to text, which makes the check
    // take it for a class.
    // NOLINTBEGIN(*-non-private-member-variables-in-classes)
    std::string job_id; // As BackupRequest::job_id() gives it
    // NOLINTEND(*-non-private-member-variables-in-classes)

    explicit operator std::string() const;
};

inline RunRequested::operator std::string() const {
    return "run of backup job " + job_id;
}

} // namespace protocol
