#pragma once

#include <string_view>

#include "BackupReports.hpp"
#include "http/Request.hpp"
#include "http/Response.hpp"
#include "web/ConnectionInfo.hpp"

namespace config {

// What is asked of one backup job: DELETE of its path removes it, and POST to
// run beneath that backs its folder up now. Each answers with the job's id
// before it is begun, even for a job the node does not have, as the Python
// node does.
class BackupJobHandler {
public:
    // Where every job's path starts.
    static constexpr std::string_view path = "/config/api/backups/";
    // For a person to read. A job's id is a BackupRequest::job_id(), in either
    // case.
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
