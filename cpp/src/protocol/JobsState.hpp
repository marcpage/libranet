#pragma once

#include <optional>
#include <string>

#include "types/Json.hpp"

namespace protocol {

// Every backup job, each as GET /config/api/backups serves it.
struct JobsState {
    static constexpr auto name = "backup.jobs_state";

    // A plain struct, but for its conversion to text, which makes the check
    // take it for a class.
    // NOLINTBEGIN(*-non-private-member-variables-in-classes)
    types::Json::Array jobs;
    // Why there are none to list, in place of them.
    std::optional<std::string> error = std::nullopt;
    // NOLINTEND(*-non-private-member-variables-in-classes)

    explicit operator std::string() const;
};

inline JobsState::operator std::string() const {
    return error ? "error: " + *error : std::to_string(jobs.size()) + " jobs";
}

} // namespace protocol
