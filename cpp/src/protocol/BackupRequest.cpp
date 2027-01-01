#include "BackupRequest.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "LocalPath.hpp"
#include "types/Json.hpp"

using protocol::BackupRequest;
using protocol::LocalPath;
using std::clamp;
using std::invalid_argument;
using std::llround;
using std::nullopt;
using std::optional;
using std::string;
using std::string_view;
using std::chrono::duration;
using types::Json;

namespace {

using Milliseconds = BackupRequest::Milliseconds;
using Seconds = duration<double>;
using RealMilliseconds = duration<double, Milliseconds::period>;

constexpr string_view directory_key = "directory";
constexpr string_view interval_key = "interval_seconds";
constexpr string_view job_id_key = "job_id";

// The interval json gives, to the millisecond, or nothing when it gives none.
// One out of range is given as one still out of range, which the constructor
// refuses. Throws invalid_argument for one that is not a number.
optional<Milliseconds> interval_of(const Json& json) {
    const auto* const interval = json.find(interval_key);

    if (nullptr == interval || interval->is_null()) {
        return nullopt;
    }

    if (!interval->is_number()) {
        throw invalid_argument("A backup's \"" + string(interval_key) + "\" must be a number");
    }

    constexpr RealMilliseconds beyond_ms = BackupRequest::max_interval_ms + Milliseconds(1);
    const RealMilliseconds given_ms = Seconds(interval->real());

    return Milliseconds(llround(clamp(given_ms, RealMilliseconds::zero(), beyond_ms).count()));
}

} // namespace

namespace protocol {

BackupRequest BackupRequest::parse(string_view text) {
    return from_json(Json::parse_utf8(text, "A backup"));
}

BackupRequest BackupRequest::from_json(const Json& json) {
    const auto* const directory = json.find(directory_key);

    if (nullptr == directory || !directory->is_string()) {
        throw invalid_argument("A backup must be a JSON object whose \"" + string(directory_key)
                               + "\" is a string");
    }

    return BackupRequest(LocalPath::parse(directory->string()), interval_of(json));
}

BackupRequest::BackupRequest(LocalPath directory, optional<Milliseconds> interval_ms)
    : m_directory(std::move(directory))
    , m_interval_ms(interval_ms) {
    if (m_interval_ms
        && (*m_interval_ms <= Milliseconds::zero() || *m_interval_ms > max_interval_ms)) {
        throw invalid_argument("A backup's \"" + string(interval_key)
                               + "\" must be from 0.001 to 1000000000");
    }
}

const LocalPath& BackupRequest::directory() const noexcept {
    return m_directory;
}

const optional<BackupRequest::Milliseconds>& BackupRequest::interval_ms() const noexcept {
    return m_interval_ms;
}

string BackupRequest::job_id() const {
    return LocalPath::request_id({m_directory.to_string()});
}

Json BackupRequest::to_json() const {
    const auto interval = m_interval_ms ? Json(Seconds(*m_interval_ms).count()) : Json();

    return Json::Object{
        {string(directory_key), m_directory.to_string()},
        {string(interval_key), interval},
        {string(job_id_key), job_id()},
    };
}

string BackupRequest::to_string() const {
    return to_json().to_string();
}

BackupRequest::operator string() const {
    const auto text = "backup job " + job_id() + " of " + m_directory.to_string();

    return m_interval_ms ? text + ", every " + std::to_string(m_interval_ms->count()) + " ms"
                         : text;
}

} // namespace protocol
