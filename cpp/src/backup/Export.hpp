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

#include "protocol/ExportRequest.hpp"
#include "storage/IDataSource.hpp"
#include "types/Constants.hpp"
#include "types/Json.hpp"

namespace backup {

// A bundle written, with all it needs, into a content archive, as a request
// asked. One thread may ask how it is going while another runs it.
// Mistaken: cppcheck loses the constructor in files `using` the class.
// cppcheck-suppress noConstructor
class Export {
public:
    using Time = std::chrono::system_clock::time_point;

    struct Settings {
        // Of the bundle, and of each extension, once decompressed.
        std::size_t max_bundle_bytes = types::max_decompressed_content_size;
        // Never written in.
        std::vector<std::filesystem::path> ignored;
    };

    Export(protocol::ExportRequest request, Time requested_at);

    // Has it reported as running, before it is run.
    void mark_running();
    // Writes the archive from what store holds, each object as it is held and
    // in order, so that the same bundle makes the same archive. What fails is
    // logged and reported, not thrown, and leaves what was at the archive's
    // path. Content that store lacks is posted as data.not_found, so that the
    // export can succeed when asked for again.
    void run(const storage::IDataSource::Ptr& store, const Settings& settings);

    // As GET /config/api/exports serves it, with no sign of the password.
    [[nodiscard]] types::Json report() const;

    ~Export() = default;

    // It is reported on from another thread than runs it, so it is neither
    // copied nor moved.
    Export(const Export&) = delete;
    Export& operator=(const Export&) = delete;
    Export(Export&&) = delete;
    Export& operator=(Export&&) = delete;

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
        std::size_t object_count = 0;
    };

    // cppcheck-suppress uninitMemberVarNoCtor
    protocol::ExportRequest m_request;
    Time m_requested_at;
    mutable std::mutex m_mutex;
    Progress m_progress; // Guarded by m_mutex

    [[nodiscard]] static std::string_view _name_of(Status status);
    void _set_progress(Progress progress);
};

} // namespace backup
