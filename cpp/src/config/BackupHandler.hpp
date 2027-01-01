#pragma once

#include <chrono>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

#include "BackupReports.hpp"
#include "http/Request.hpp"
#include "http/Response.hpp"
#include "types/Json.hpp"
#include "web/ConnectionInfo.hpp"

namespace config {

// One kind of the node's backup work, at its path: GET lists every one last
// reported, and POST asks for one, answered with its id before it is begun.
// Whether what is asked for can be done, as whether a folder is there, is for
// the work to report.
class BackupHandler {
public:
    using Milliseconds = std::chrono::milliseconds;

    static constexpr std::string_view builds_path = "/config/api/builds";
    static constexpr std::string_view exports_path = "/config/api/exports";
    static constexpr std::string_view restores_path = "/config/api/restores";
    static constexpr std::string_view jobs_path = "/config/api/backups";

    // POST takes a protocol::BuildRequest. Before the first report, a client
    // is told to ask again after retry_after_ms, rounded up to the second.
    // reports must outlive this.
    [[nodiscard]] static BackupHandler for_builds(const BackupReports& reports,
                                                  Milliseconds retry_after_ms);
    // As for_builds(), but POST takes a protocol::ExportRequest.
    [[nodiscard]] static BackupHandler for_exports(const BackupReports& reports,
                                                   Milliseconds retry_after_ms);
    // As for_builds(), but POST takes a protocol::RestoreRequest.
    [[nodiscard]] static BackupHandler for_restores(const BackupReports& reports,
                                                    Milliseconds retry_after_ms);
    // As for_builds(), but POST takes a protocol::BackupRequest: a job to keep,
    // or to change. What is asked of one job is BackupJobHandler's.
    [[nodiscard]] static BackupHandler for_jobs(const BackupReports& reports,
                                                Milliseconds retry_after_ms);

    // Throws what posting the request throws.
    void operator()(const http::Request& request, http::Response& response,
                    const web::ConnectionInfo& connection) const;

private:
    // A plain struct, whichever kind of work it is of.
    struct Report {
        types::Json::Array entries;
        std::optional<std::string> error; // In place of them
    };

    struct Work {
        std::string_view path;
        std::string_view list_key; // What GET lists them as: "builds"
        std::string_view id_key;   // What POST gives the id as: "build_id"
        // Nothing before the first report.
        std::function<std::optional<Report>()> last_report;
        // Posts what a body asks for, and gives its id. Throws
        // std::invalid_argument, saying why, for one that cannot be used.
        std::function<std::string(std::string_view)> post;
    };

    BackupHandler(Work work, Milliseconds retry_after_ms);

    // With what report lists, or 503 when there is none yet.
    void _answer_list(std::optional<Report> report, http::Response& response) const;
    // With 202 once what request asks for is posted, or 400 when it cannot be
    // used.
    void _answer_post(const http::Request& request, http::Response& response,
                      const web::ConnectionInfo& connection) const;

    Work m_work;
    Milliseconds m_retry_after_ms;
};

} // namespace config
