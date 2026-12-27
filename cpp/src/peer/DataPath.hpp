#pragma once

#include <string>

#include "http/ApiPaths.hpp"
#include "storage/Identifier.hpp"

namespace peer {

class DataPath {
public:
    // Where a node serves the content identifier names (HttpApi §5).
    [[nodiscard]] static std::string of(const storage::Identifier& identifier);

    DataPath() = delete;
    ~DataPath() = delete;
    DataPath(const DataPath&) = delete;
    DataPath& operator=(const DataPath&) = delete;
    DataPath(DataPath&&) = delete;
    DataPath& operator=(DataPath&&) = delete;
};

inline std::string DataPath::of(const storage::Identifier& identifier) {
    return std::string(http::data_path_prefix) + identifier.to_string();
}

} // namespace peer
