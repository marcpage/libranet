#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "bundle/AttributeRecorder.hpp"
#include "protocol/BuildRequest.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"
#include "types/Constants.hpp"
#include "types/Json.hpp"

namespace backup {

// A folder being made into a bundle, as a request asked.
class Build {
public:
    using Clock = std::chrono::system_clock;

    struct Settings {
        std::size_t max_object_bytes = types::max_block_size;
        bundle::AttributeRecorder recorder;
        // Treated as though they were not there.
        std::vector<std::filesystem::path> ignored;
    };

    Build(protocol::BuildRequest request, Clock::time_point requested_at);
    ~Build() = default;

    // Says that it is running, for a report made before run() is called.
    void begin();
    // Builds the folder into store, and logs each path left out. What goes
    // wrong is logged and reported, and not thrown. It is called once.
    void run(const storage::IDataSource::Ptr& store, const Settings& settings);

    // As GET /config/api/builds serves it. Any thread may ask, even while
    // run() is under way.
    [[nodiscard]] types::Json report() const;

    // A mutex is neither copied nor moved.
    Build(const Build&) = delete;
    Build& operator=(const Build&) = delete;
    Build(Build&&) = delete;
    Build& operator=(Build&&) = delete;

private:
    enum class Status : std::uint8_t {
        Waiting,
        Running,
        Done,
        Failed,
    };

    struct Progress {
        // cppcheck-suppress uninitMemberVarNoCtor
        Status status = Status::Waiting;
        std::optional<std::string> error;
        std::optional<Clock::time_point> finished_at;
        std::optional<storage::Identifier> bundle;
        std::size_t skipped = 0;
    };

    protocol::BuildRequest m_request;
    Clock::time_point m_requested_at;
    mutable std::mutex m_mutex;
    Progress m_progress; // Guarded by m_mutex

    [[nodiscard]] static std::string_view _name_of(Status status);
    void _set_progress(Progress progress);
};

} // namespace backup
