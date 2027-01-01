#include "BuildRequest.hpp"

#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "BackupMembers.hpp"
#include "LocalPath.hpp"
#include "RequestPassword.hpp"
#include "types/Json.hpp"

using protocol::directory_member;
using protocol::LocalPath;
using protocol::RequestPassword;
using std::invalid_argument;
using std::optional;
using std::string;
using std::string_view;
using types::Json;

namespace {

constexpr string_view root = "/";

// The directory request names. Throws invalid_argument for one that names
// none, or not as a local path.
LocalPath directory_of(const Json& request) {
    const auto* const directory = request.find(directory_member);

    if (nullptr == directory || !directory->is_string()) {
        throw invalid_argument("A build must be a JSON object whose \"" + string(directory_member)
                               + "\" is a string");
    }

    return LocalPath::parse(directory->string());
}

} // namespace

namespace protocol {

BuildRequest BuildRequest::parse(string_view text) {
    const auto request = Json::parse_utf8(text, "A build");

    return BuildRequest(directory_of(request), RequestPassword::password_in(request, "A build"));
}

BuildRequest::BuildRequest(LocalPath directory, optional<string> password)
    : m_directory(std::move(directory))
    , m_password(RequestPassword::not_empty(std::move(password))) {
    if (root == m_directory.to_string()) {
        throw invalid_argument("A directory to build must not be the root, "
                               "which has nothing beside it");
    }
}

string BuildRequest::build_id() const {
    return LocalPath::request_id({m_directory.to_string()});
}

const LocalPath& BuildRequest::directory() const noexcept {
    return m_directory;
}

const optional<string>& BuildRequest::password() const noexcept {
    return m_password;
}

BuildRequest::operator string() const {
    const auto text = "build " + build_id() + " of " + m_directory.to_string();

    return m_password ? text + ", with a password" : text;
}

} // namespace protocol
