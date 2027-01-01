#pragma once

#include <string_view>

#include "BackupReports.hpp"
#include "http/Request.hpp"
#include "http/Response.hpp"
#include "web/ConnectionInfo.hpp"

namespace config {

// What is asked of one backup job, which its path names: DELETE removes it,
// and POST to run beneath it backs its folder up now. Each is answered with
// the job's id before it is begun, and a job the node does not have is
// accepted like any other, as the Python node does: which there are is for
// the backup work to know.
class BackupJobHandler {
public:
    // Where every job's path starts.
    static constexpr std::string_view path = "/config/api/backups/";
    // As a person reads them. A job's id is a BackupRequest::job_id(), in
    // either case.
    static constexpr std::string_view job_path = "/config/api/backups/{job_id}";
    static constexpr std::string_view run_path = "/config/api/backups/{job_id}/run";

    // reports must outlive this.
    explicit BackupJobHandler(const BackupReports& reports);

    // Throws what posting the request throws.
    void operator()(const http::Request& request, http::Response& response,
                    const web::ConnectionInfo& connection) const;

private:
    const BackupReports* m_reports;
};

} // namespace config
