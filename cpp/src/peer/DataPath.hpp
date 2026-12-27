#pragma once

#include <string>

#include "http/ApiPaths.hpp"
#include "storage/Identifier.hpp"

namespace peer {

// Where a node serves the content identifier names (HttpApi §5).
[[nodiscard]] inline std::string data_path(const storage::Identifier& identifier) {
    return std::string(http::data_path_prefix) + identifier.to_string();
}

} // namespace peer
