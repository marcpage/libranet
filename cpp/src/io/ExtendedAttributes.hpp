#pragma once

#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace io {

// Those of a file or folder, on Linux and macOS. A symlink at a path is not
// followed, and a filesystem that keeps none has none. Names are as the
// platform has them, which may not be UTF-8.
class ExtendedAttributes {
public:
    using Data = std::vector<std::byte>;

    // In order. Throws std::system_error when they cannot be listed.
    [[nodiscard]] static std::vector<std::string> names(const std::filesystem::path& path);

    // None when there is no attribute called name. Throws std::system_error
    // when it cannot be read.
    [[nodiscard]] static std::optional<Data> value(const std::filesystem::path& path,
                                                   const std::string& name);

    // On what descriptor has open, in place of any value it had. Throws
    // std::system_error when the platform refuses it.
    static void set(int descriptor, const std::string& name, const Data& new_value);

    ExtendedAttributes() = delete;
    ~ExtendedAttributes() = delete;
    ExtendedAttributes(const ExtendedAttributes&) = delete;
    ExtendedAttributes& operator=(const ExtendedAttributes&) = delete;
    ExtendedAttributes(ExtendedAttributes&&) = delete;
    ExtendedAttributes& operator=(ExtendedAttributes&&) = delete;
};

} // namespace io
