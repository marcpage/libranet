#include "ExportRequest.hpp"

#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "BackupMembers.hpp"
#include "LocalPath.hpp"
#include "OnConflict.hpp"
#include "RequestPassword.hpp"
#include "storage/Identifier.hpp"
#include "types/Json.hpp"

using protocol::LocalPath;
using protocol::OnConflict;
using protocol::RequestPassword;
using std::invalid_argument;
using std::optional;
using std::string;
using std::string_view;
using storage::Identifier;
using types::Json;

namespace protocol {

ExportRequest ExportRequest::parse(string_view text) {
    const auto request = Json::parse_utf8(text, "An export");
    const auto* const bundle = request.find(bundle_member);
    const auto* const archive = request.find(archive_member);

    if (nullptr == bundle || !bundle->is_string() || nullptr == archive
        || !archive->is_string()) {
        throw invalid_argument("An export must be a JSON object whose \"bundle\" and "
                               "\"archive\" are strings");
    }

    return ExportRequest(Identifier::parse(bundle->string()),
                         LocalPath::parse(archive->string()),
                         OnConflict::behavior_in(request),
                         RequestPassword::password_in(request, "An export"));
}

ExportRequest::ExportRequest(Identifier bundle,
                             LocalPath archive,
                             OnConflict::Behavior on_conflict,
                             optional<string> password)
    : m_bundle(std::move(bundle))
    , m_archive(std::move(archive))
    , m_on_conflict(on_conflict)
    , m_password(RequestPassword::not_empty(std::move(password))) {
    if ("/" == m_archive.to_string()) {
        throw invalid_argument("An export's \"archive\" must not be the root");
    }
}

const Identifier& ExportRequest::bundle() const noexcept {
    return m_bundle;
}

const LocalPath& ExportRequest::archive() const noexcept {
    return m_archive;
}

OnConflict::Behavior ExportRequest::on_conflict() const noexcept {
    return m_on_conflict;
}

const optional<string>& ExportRequest::password() const noexcept {
    return m_password;
}

string ExportRequest::export_id() const {
    return LocalPath::request_id({m_bundle.to_string(), m_archive.to_string()});
}

ExportRequest::operator string() const {
    return "export " + export_id() + " of " + m_bundle.to_string() + " to " + m_archive.to_string()
           + (OnConflict::Behavior::Overwrite == m_on_conflict ? ", overwriting" : "")
           + (m_password ? ", with a password" : "");
}

} // namespace protocol
