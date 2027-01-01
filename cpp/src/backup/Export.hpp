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
#include "types/Json.hpp"

namespace backup {

// A bundle written, with all it needs, into a content archive, as a request
// asked. One thread may ask how it is going while another runs it.
class Export {
public:
    using Time = std::chrono::system_clock::time_point;

    // The bundle, and each extension of it, is read to at most
    // max_bundle_bytes once decompressed.
    Export(protocol::ExportRequest request, Time requested_at, std::size_t max_bundle_bytes);
    ~Export() = default;

    // Has it reported as running, before it is run.
    void begin();
    // Writes the archive from what store holds, each object as it is held and
    // in order, so that the same bundle makes the same archive. What fails is
    // logged and reported, not thrown, and leaves what was at the archive's
    // path. Content that store lacks is posted as data.not_found, so that the
    // export can succeed when asked for again. Nothing is written within
    // ignored.
    void run(const storage::IDataSource::Ptr& store,
             const std::vector<std::filesystem::path>& ignored);

    // As GET /config/api/exports serves it, with no sign of the password.
    [[nodiscard]] types::Json report() const;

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

    // How many objects were written, or else what the store lacks.
    struct Outcome {
        std::size_t objects = 0;
        storage::IDataSource::Identifiers missing;
    };

    // Mistaken: cppcheck loses the constructor in files `using` the class.
    // cppcheck-suppress uninitMemberVarPrivate
    protocol::ExportRequest m_request;
    Time m_requested_at;
    // cppcheck-suppress uninitMemberVarPrivate
    std::size_t m_max_bundle_bytes;
    mutable std::mutex m_mutex;
    Status m_status = Status::Waiting;  // Guarded by m_mutex
    std::optional<std::string> m_error; // Guarded by m_mutex
    std::optional<Time> m_finished_at;  // Guarded by m_mutex
    std::size_t m_objects = 0;          // Guarded by m_mutex

    [[nodiscard]] static std::string_view _text(Status status);
    [[nodiscard]] Outcome _write(const storage::IDataSource::Ptr& store,
                                 const std::vector<std::filesystem::path>& ignored) const;
    void _finish(std::size_t objects);
    void _fail(const std::string& why);
};

} // namespace backup
