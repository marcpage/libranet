#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

#include "Shipped.hpp"
#include "storage/Identifier.hpp"
#include "types/Json.hpp"

namespace app {

// The names the node serves applications at (HttpApi §13), kept in a file in
// the data directory, which is read again once it has changed. A name is taken
// whatever its case.
class Registry {
public:
    // The file cannot be read, or holds no registry. what() names it, so it is
    // not for any client to see.
    class Unreadable : public std::runtime_error {
    public:
        using std::runtime_error::runtime_error;
    };

    struct Application {
        storage::Identifier bundle;
        // Never for config, which is neither trusted nor untrusted (§13.5).
        bool is_trusted = false;
    };

    // By name, in lower case.
    using Applications = std::map<std::string, Application>;

    struct Place {
        std::string name;
        Application application;
        // What follows the name, so empty for "/movie" and "/" for "/movie/".
        // For the root application, the whole path.
        std::string path;
    };

    // The root application, which has each path that names no other.
    static constexpr std::string_view root_name = "/";
    // The /config application (§2.3). It is registered, but its name is
    // reserved, so place_of() never gives it.
    static constexpr std::string_view config_name = "config";

    // {"applications": {"<name>": "<bundle>"}, "trusted": ["<name>"]}, as the
    // file and each list of the applications hold them (§13.4).
    [[nodiscard]] static types::Json to_json(const Applications& applications);

    // Holds initial until the file is first written, each trusted but config.
    // Throws std::invalid_argument for a name in initial that is not one path
    // segment, in UTF-8, or "/", for any other reserved name (§2), and for two
    // names that differ only in case.
    Registry(const std::filesystem::path& data_dir, const Shipped::BundlesByName& initial);

    [[nodiscard]] const std::filesystem::path& file() const noexcept;

    // Each method below throws Unreadable, but for a path that is no
    // application's whatever the file holds. One that changes the file then
    // leaves it as it is, and throws std::runtime_error when it cannot be
    // written.

    [[nodiscard]] Applications applications() const;

    // For a path percent-decoded, as "/movie/index.html". Nothing for a path
    // whose first segment is a reserved name, or for one that names no
    // application when there is no root application.
    [[nodiscard]] std::optional<Place> place_of(std::string_view path) const;
    // As place_of(), but on /config's port (§2.3), which serves the /config
    // application alone, and never at /config/api or beneath it.
    [[nodiscard]] std::optional<Place> config_place_of(std::string_view path) const;

    // In place of any other of its name. It is trusted only if it was before,
    // from the same bundle (§13.5). Throws std::invalid_argument for a name the
    // constructor refuses.
    void add(std::string_view given_name, const storage::Identifier& bundle);
    // Whether there is an application of this name. Throws
    // std::invalid_argument for config.
    bool set_trusted(std::string_view given_name, bool new_trusted);
    // Whether there was an application of this name.
    bool remove(std::string_view name);

    ~Registry() = default;

    Registry(const Registry&) = delete;
    Registry& operator=(const Registry&) = delete;
    Registry(Registry&&) = delete;
    Registry& operator=(Registry&&) = delete;

private:
    // What tells the file from one it replaced, without reading it.
    struct Version {
        std::uintmax_t inode = 0;
        std::uintmax_t size = 0;
        std::filesystem::file_time_type modified;
    };

    struct Cached {
        Version version;
        Applications applications;
    };

    std::filesystem::path m_file;
    Applications m_initial;
    // Held from reading the file to replacing it, so that no change is lost.
    mutable std::mutex m_mutex;
    // What was last read. Guarded by m_mutex.
    mutable std::optional<Cached> m_cached;

    // Each is called with m_mutex held.
    [[nodiscard]] Applications _current() const;
    void _save(const Applications& changed);
    [[nodiscard]] std::optional<Version> _version() const;
};

} // namespace app
