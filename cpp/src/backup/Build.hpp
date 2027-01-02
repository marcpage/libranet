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

#include "bundle/AttributeTransfer.hpp"
#include "protocol/BuildRequest.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"
#include "types/Constants.hpp"
#include "types/Json.hpp"
#include "types/SharedSettings.hpp"

namespace backup {

// A folder being made into a bundle, as a request asked: the next version of
// the bundle recorded beside it, when there is one.
class Build {
public:
    using Time = std::chrono::system_clock::time_point;

    struct Settings {
        static constexpr std::size_t default_max_layers = types::default_max_update_layers;

        std::size_t max_object_bytes = types::max_block_size;
        // The most update layers above the last bundle stored whole.
        std::size_t max_layers = default_max_layers;
        // Of a bundle read back, once decompressed.
        std::size_t max_bundle_bytes = types::max_decompressed_content_size;
        bundle::AttributeTransfer attribute_transfer;
        // Treated as though they were not there.
        std::vector<std::filesystem::path> ignored;
    };

    Build(protocol::BuildRequest request, Time requested_at);

    // Says that it is running, for a report made before run() is called.
    void mark_running();
    // Builds the folder into store, records its bundle beside it, and logs
    // each path left out. The bundle recorded is kept when nothing changed
    // since and it is protected alike. What goes wrong is logged and reported,
    // and not thrown. It is called once.
    void run(const storage::IDataSource::Ptr& store, const Settings& settings);

    // As GET /config/api/builds serves it. Any thread may ask, even while
    // run() is under way.
    [[nodiscard]] types::Json report() const;

    ~Build() = default;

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
        std::optional<Time> finished_at;
        std::optional<storage::Identifier> bundle;
        // The one recorded before.
        std::optional<storage::Identifier> previous;
        std::size_t skipped_count = 0;
    };

    protocol::BuildRequest m_request;
    Time m_requested_at;
    mutable std::mutex m_mutex;
    Progress m_progress; // Guarded by m_mutex

    [[nodiscard]] static std::string_view _name_of(Status status);
    void _set_progress(Progress progress);
};

} // namespace backup
