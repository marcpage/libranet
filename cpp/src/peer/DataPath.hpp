#pragma once

#include <string>

#include "http/Request.hpp"
#include "storage/Identifier.hpp"

namespace peer {

class DataPath {
public:
    // Where a node serves the content identifier names (HttpApi §5).
    [[nodiscard]] static std::string of(const storage::Identifier& identifier);
    // The request for the content identifier names.
    [[nodiscard]] static http::Request get(const storage::Identifier& identifier);
    // The put of body, the content identifier names as it is stored (HttpApi
    // §7), which may be compressed.
    [[nodiscard]] static http::Request put(const storage::Identifier& identifier,
                                           std::string body);

    DataPath() = delete;
    ~DataPath() = delete;
    DataPath(const DataPath&) = delete;
    DataPath& operator=(const DataPath&) = delete;
    DataPath(DataPath&&) = delete;
    DataPath& operator=(DataPath&&) = delete;
};

} // namespace peer
