#include "JobsFile.hpp"

#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "io/FileReader.hpp"
#include "io/SafeWriteFile.hpp"
#include "protocol/BackupRequest.hpp"
#include "storage/Identifier.hpp"
#include "types/Converter.hpp"
#include "types/Json.hpp"

using backup::JobsFile;
using io::FileReader;
using io::SafeWriteFile;
using protocol::BackupRequest;
using std::abs;
using std::int64_t;
using std::invalid_argument;
using std::llround;
using std::multimap;
using std::nullopt;
using std::optional;
using std::runtime_error;
using std::size_t;
using std::string;
using std::string_view;
using std::chrono::duration;
using std::filesystem::exists;
using std::filesystem::path;
using storage::Identifier;
using types::Converter;
using types::Json;

namespace {

using Seconds = duration<double>;
using RealMicroseconds = duration<double, JobsFile::Time::period>;

constexpr string_view file_name = "backup_jobs.json";

// The members of the objects the file holds.
constexpr auto jobs_member = "jobs";
constexpr auto latest_member = "latest";
constexpr auto bundle_member = "bundle";
constexpr auto made_at_member = "made_at";
constexpr auto digest_member = "entries_digest";
constexpr auto skipped_member = "skipped";
constexpr auto layering_member = "layering";
constexpr auto layers_member = "layers";
constexpr auto extensions_member = "extensions";

// The year 10000, which no backup is made in, and which Time can hold.
constexpr Seconds end_of_time(253'402'300'800.0);

// MARK: Reading JSON

// Each throws invalid_argument for a member that is missing, or is not what it
// must be.

const string& text_in(const Json& object, const string& key) {
    const auto* const value = object.find(key);

    if (nullptr == value || !value->is_string()) {
        throw invalid_argument("\"" + key + "\" must be a string");
    }

    return value->string();
}

size_t count_in(const Json& object, const string& key) {
    const auto* const value = object.find(key);

    if (nullptr == value || !value->is_integer() || value->integer() < 0) {
        throw invalid_argument("\"" + key + "\" must be a non-negative integer");
    }

    return static_cast<size_t>(value->integer());
}

JobsFile::Time time_in(const Json& object, const string& key) {
    const auto* const value = object.find(key);

    if (nullptr == value || !value->is_number() || abs(value->real()) >= end_of_time.count()) {
        throw invalid_argument("\"" + key + "\" must be a time in seconds, before the year 10000");
    }

    const RealMicroseconds since_epoch = Seconds(value->real());

    return JobsFile::Time(JobsFile::Time::duration(llround(since_epoch.count())));
}

// The member of object named key, or null when it is null or left out.
const Json* optional_in(const Json& object, string_view key) {
    const auto* const value = object.find(key);

    return nullptr == value || value->is_null() ? nullptr : value;
}

optional<JobsFile::Layering> layering_of(const Json& latest) {
    const auto* const value = optional_in(latest, layering_member);

    if (nullptr == value) {
        return nullopt;
    }

    const JobsFile::Layering layering{
        count_in(*value, layers_member),
        count_in(*value, extensions_member),
    };

    if (layering.extension_count < layering.layer_count) {
        throw invalid_argument("\"layering\" must not have fewer extensions than layers");
    }

    return layering;
}

optional<JobsFile::Latest> latest_of(const Json& job) {
    const auto* const value = optional_in(job, latest_member);

    if (nullptr == value) {
        return nullopt;
    }

    return JobsFile::Latest{
        Identifier::parse(text_in(*value, bundle_member)),
        time_in(*value, made_at_member),
        text_in(*value, digest_member),
        count_in(*value, skipped_member),
        layering_of(*value),
    };
}

// The jobs text holds. Throws invalid_argument when it holds none.
JobsFile::Jobs parse_jobs(string_view text) {
    if (!Converter::is_utf8(text)) {
        throw invalid_argument("The backup jobs must be UTF-8");
    }

    const auto held = Json::parse(text);
    const auto* const listed = held.find(jobs_member);

    if (nullptr == listed || !listed->is_array()) {
        throw invalid_argument("The backup jobs must be an object with a \"jobs\" array");
    }

    JobsFile::Jobs jobs;

    for (const auto& value : listed->array()) {
        const auto request = BackupRequest::from_json(value);

        if (!jobs.emplace(request.job_id(), JobsFile::Job{request, latest_of(value)}).second) {
            throw invalid_argument("Two backup jobs must not have the same folder: "
                                   + request.directory().to_string());
        }
    }

    return jobs;
}

// MARK: Writing JSON

Json json_of(const optional<JobsFile::Layering>& layering) {
    if (!layering) {
        return {};
    }

    return Json::Object{
        {layers_member, static_cast<int64_t>(layering->layer_count)},
        {extensions_member, static_cast<int64_t>(layering->extension_count)},
    };
}

Json json_of(const optional<JobsFile::Latest>& latest) {
    if (!latest) {
        return {};
    }

    return Json::Object{
        {bundle_member, latest->bundle.to_string()},
        {made_at_member, Seconds(latest->made_at.time_since_epoch()).count()},
        {digest_member, latest->entries_digest},
        {skipped_member, static_cast<int64_t>(latest->skipped_count)},
        {layering_member, json_of(latest->layering)},
    };
}

// The text of a file that holds jobs, in the order of their folders.
string text_of(const JobsFile::Jobs& jobs) {
    // With two for one folder, if jobs has them, so that they are refused.
    multimap<string_view, const JobsFile::Job*> by_folder;

    for (const auto& [job_id, job] : jobs) {
        by_folder.emplace(job.request.directory().to_string(), &job);
    }

    Json::Array listed;

    for (const auto& [folder, job] : by_folder) {
        auto value = job->request.to_json();

        // The folder gives it.
        value.object().erase("job_id");
        value[latest_member] = json_of(job->latest);
        listed.push_back(std::move(value));
    }

    return Json(Json::Object{{jobs_member, std::move(listed)}}).to_file_text();
}

} // namespace

namespace backup {

JobsFile::JobsFile(const path& data_dir)
    : m_file(data_dir / file_name) {}

const path& JobsFile::file() const noexcept {
    return m_file;
}

JobsFile::Jobs JobsFile::load() const {
    try {
        return exists(m_file) ? parse_jobs(FileReader(m_file).read_all()) : Jobs();
    } catch (const invalid_argument& error) {
        throw Unreadable("Cannot use the backup jobs in " + m_file.string() + ": " + error.what());
    } catch (const runtime_error& error) {
        throw Unreadable(string("Cannot read the backup jobs: ") + error.what());
    }
}

void JobsFile::save(const Jobs& jobs) const {
    const auto text = text_of(jobs);

    (void)parse_jobs(text);
    (void)load();
    SafeWriteFile(m_file).write(text);
}

} // namespace backup
