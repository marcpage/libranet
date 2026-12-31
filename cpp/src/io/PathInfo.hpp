#pragma once

#include <filesystem>
#include <memory>

namespace io {

// A path that can be asked about what it names, whatever the platform. What
// is found is kept, so one must not be asked by two threads at once, even
// where it is const.
class PathInfo {
public:
    explicit PathInfo(std::filesystem::path file);
    ~PathInfo();

    PathInfo(const PathInfo& other);
    PathInfo& operator=(const PathInfo& other);
    PathInfo(PathInfo&& other) noexcept;
    PathInfo& operator=(PathInfo&& other) noexcept;

    [[nodiscard]] const std::filesystem::path& path() const noexcept;

    // Whether both name one file or directory, under whatever names. A
    // symlink is itself, not what it leads to, and a path that names nothing
    // is the same as none. Throws std::system_error when either cannot be
    // looked at.
    [[nodiscard]] bool same_as(const PathInfo& other) const;

private:
    class Data;

    std::filesystem::path m_path;
    // None until something is asked.
    mutable std::unique_ptr<Data> m_data;

    [[nodiscard]] Data& _data() const;
};

} // namespace io
