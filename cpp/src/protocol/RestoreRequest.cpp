#include "RestoreRequest.hpp"

#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "LocalPath.hpp"
#include "OnConflict.hpp"
#include "storage/Identifier.hpp"
#include "types/Converter.hpp"
#include "types/Json.hpp"

using std::invalid_argument;
using std::string;
using std::string_view;
using storage::Identifier;
using types::Converter;
using types::Json;

namespace protocol {

RestoreRequest RestoreRequest::parse(string_view text) {
    // Json takes any bytes in a string, but no answer could name such a
    // directory.
    if (!Converter::is_utf8(text)) {
        throw invalid_argument("A restore must be text in UTF-8");
    }

    const auto request = Json::parse(text);
    const auto* const bundle = request.find("bundle");
    const auto* const directory = request.find("directory");

    if (nullptr == bundle || !bundle->is_string() || nullptr == directory
        || !directory->is_string()) {
        throw invalid_argument("A restore must be a JSON object whose \"bundle\" and "
                               "\"directory\" are strings");
    }

    return RestoreRequest(Identifier::parse(bundle->string()),
                          LocalPath::parse(directory->string()),
                          OnConflict::behavior_in(request));
}

RestoreRequest::RestoreRequest(Identifier bundle,
                               LocalPath directory,
                               OnConflict::Behavior on_conflict)
    : m_bundle(std::move(bundle))
    , m_directory(std::move(directory))
    , m_on_conflict(on_conflict) {}

const Identifier& RestoreRequest::bundle() const noexcept {
    return m_bundle;
}

const LocalPath& RestoreRequest::directory() const noexcept {
    return m_directory;
}

OnConflict::Behavior RestoreRequest::on_conflict() const noexcept {
    return m_on_conflict;
}

string RestoreRequest::restore_id() const {
    return LocalPath::request_id({m_bundle.to_string(), m_directory.to_string()});
}

RestoreRequest::operator string() const {
    return "restore " + restore_id() + " of " + m_bundle.to_string() + " into "
           + m_directory.to_string()
           + (OnConflict::Behavior::Overwrite == m_on_conflict ? ", overwriting" : "");
}

} // namespace protocol
