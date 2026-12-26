#pragma once

#include <string>

#include "storage/Identifier.hpp"
#include "types/Constants.hpp"

namespace peer {

// Where a node serves the content identifier names (HttpApi §5).
[[nodiscard]] inline std::string data_path(const storage::Identifier& identifier) {
    return std::string(types::data_path_prefix) + identifier.to_string();
}

} // namespace peer
