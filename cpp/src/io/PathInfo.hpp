#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>

namespace io {

// A path that can be asked about what it names, whatever the platform. What
// is found is kept, so one must not be asked by two threads at once, even
// where it is const.
class PathInfo {
public:
    // To the microsecond, as a bundle records it.
    using Time = std::chrono::time_point<std::chrono::system_clock, std::chrono::microseconds>;

    enum class Kind : std::uint8_t {
        File,
        Directory,
        Symlink,
        Other, // As a socket, a FIFO, or a device
    };

    struct Details {
        Kind kind = Kind::Other;
        std::uint64_t size = 0;
        // Cut to the microsecond. None when outside the years 1 to 9999.
        std::optional<Time> modified;
        // Rounded to the microsecond. None when outside the years 1 to 9999,
        // or on Linux.
        std::optional<Time> created;
        // Whether its owner may, whoever is asking.
        bool writable = false;
        bool executable = false;
    };

    // What descriptor has open, whatever file has come to name since. Throws
    // std::system_error when it cannot be looked at.
    [[nodiscard]] static PathInfo of_open(std::filesystem::path file, int descriptor);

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

    // Those of a symlink are its own. None when the path names nothing.
    // Throws std::system_error when it cannot be looked at.
    [[nodiscard]] std::optional<Details> details() const;

private:
    class Data;

    std::filesystem::path m_path;
    // None until something is asked.
    mutable std::unique_ptr<Data> m_data;

    [[nodiscard]] Data& _data() const;
};

} // namespace io
