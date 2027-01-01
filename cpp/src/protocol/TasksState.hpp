#pragma once

#include <optional>
#include <string>

#include "types/Json.hpp"

namespace protocol {

// Every task the node knows of, each as GET /config/api/builds, /exports, or
// /restores serves it.
struct TasksState {
    static constexpr auto name = "backup.tasks_state";

    // A plain struct, but for its conversion to text, which makes the check
    // take it for a class.
    // NOLINTBEGIN(*-non-private-member-variables-in-classes)
    types::Json::Array builds;
    types::Json::Array exports;
    types::Json::Array restores;
    // Why there are none to list, in place of them.
    std::optional<std::string> error = std::nullopt;
    // NOLINTEND(*-non-private-member-variables-in-classes)

    explicit operator std::string() const;
};

inline TasksState::operator std::string() const {
    return error ? "error: " + *error
                 : std::to_string(builds.size()) + " builds, " + std::to_string(exports.size())
                       + " exports, " + std::to_string(restores.size()) + " restores";
}

} // namespace protocol
