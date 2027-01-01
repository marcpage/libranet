#pragma once

#include <cstdint>
#include <string>

#include "types/Json.hpp"

namespace protocol {

// What a request to write on this machine says, as "on_conflict", to do about
// what is already there.
class OnConflict {
public:
    enum class Behavior : std::uint8_t {
        Refuse,
        Overwrite,
    };

    // Refuse, when request does not say. Throws std::invalid_argument for
    // anything other than "refuse" and "overwrite".
    [[nodiscard]] static Behavior behavior_in(const types::Json& request);
    // As a request says it.
    [[nodiscard]] static std::string to_string(Behavior behavior);

    OnConflict() = delete;
    ~OnConflict() = delete;
    OnConflict(const OnConflict&) = delete;
    OnConflict& operator=(const OnConflict&) = delete;
    OnConflict(OnConflict&&) = delete;
    OnConflict& operator=(OnConflict&&) = delete;
};

} // namespace protocol
