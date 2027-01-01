#pragma once

namespace protocol {

// The members of the requests for backup work, and of the reports on it, which
// /config answers with.
constexpr auto archive_member = "archive";
constexpr auto build_id_member = "build_id";
constexpr auto bundle_member = "bundle";
constexpr auto directory_member = "directory";
constexpr auto error_member = "error";
constexpr auto export_id_member = "export_id";
constexpr auto finished_at_member = "finished_at";
constexpr auto interval_member = "interval_seconds";
constexpr auto job_id_member = "job_id";
constexpr auto on_conflict_member = "on_conflict";
constexpr auto requested_at_member = "requested_at";
constexpr auto restore_id_member = "restore_id";
constexpr auto skipped_member = "skipped";
constexpr auto status_member = "status";

// What a report's status may be.
constexpr auto waiting_status = "waiting";
constexpr auto running_status = "running";
constexpr auto done_status = "done";
constexpr auto failed_status = "failed";

} // namespace protocol
