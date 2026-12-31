#include "ExportRequest.hpp"

#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "LocalPath.hpp"
#include "OnConflict.hpp"
#include "storage/Identifier.hpp"
#include "types/Converter.hpp"
#include "types/Json.hpp"

using protocol::LocalPath;
using protocol::OnConflict;
using std::invalid_argument;
using std::nullopt;
using std::optional;
using std::string;
using std::string_view;
using storage::Identifier;
using types::Converter;
using types::Json;

namespace {

// The password request gives, or none when it is left out or null. Throws
// invalid_argument for one that is not a string.
optional<string> password_in(const Json& request) {
    const auto* const password = request.find("password");

    if (nullptr == password || password->is_null()) {
        return nullopt;
    }

    if (!password->is_string()) {
        throw invalid_argument("An export's \"password\" must be a string");
    }

    return password->string();
}

} // namespace

namespace protocol {

ExportRequest ExportRequest::parse(string_view text) {
    // Json takes any bytes in a string, but no answer could name such an
    // archive.
    if (!Converter::is_utf8(text)) {
        throw invalid_argument("An export must be text in UTF-8");
    }

    const auto request = Json::parse(text);
    const auto* const bundle = request.find("bundle");
    const auto* const archive = request.find("archive");

    if (nullptr == bundle || !bundle->is_string() || nullptr == archive
        || !archive->is_string()) {
        throw invalid_argument("An export must be a JSON object whose \"bundle\" and "
                               "\"archive\" are strings");
    }

    return ExportRequest(Identifier::parse(bundle->string()),
                         LocalPath::parse(archive->string()),
                         OnConflict::behavior_in(request),
                         password_in(request));
}

ExportRequest::ExportRequest(Identifier bundle,
                             LocalPath archive,
                             OnConflict::Behavior on_conflict,
                             optional<string> password)
    : m_bundle(std::move(bundle))
    , m_archive(std::move(archive))
    , m_on_conflict(on_conflict)
    , m_password(std::move(password)) {
    if ("/" == m_archive.to_string()) {
        throw invalid_argument("An export's \"archive\" must not be the root");
    }

    if (m_password && m_password->empty()) {
        throw invalid_argument("A password must not be empty; leave it out for none");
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
