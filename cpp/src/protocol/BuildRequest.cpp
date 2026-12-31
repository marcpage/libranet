#include "BuildRequest.hpp"

#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "LocalPath.hpp"
#include "types/Converter.hpp"
#include "types/Json.hpp"

using protocol::LocalPath;
using std::invalid_argument;
using std::nullopt;
using std::optional;
using std::string;
using std::string_view;
using types::Converter;
using types::Json;

namespace {

constexpr string_view directory_key = "directory";
constexpr string_view password_key = "password";
constexpr string_view root = "/";

// The directory request names. Throws invalid_argument for one that names
// none, or not as a local path.
LocalPath directory_of(const Json& request) {
    const auto* const directory = request.find(directory_key);

    if (nullptr == directory || !directory->is_string()) {
        throw invalid_argument("A build must be a JSON object whose \"" + string(directory_key)
                               + "\" is a string");
    }

    return LocalPath::parse(directory->string());
}

// The password request gives, or none when it is left out or null. Throws
// invalid_argument for one that is not a string.
optional<string> password_of(const Json& request) {
    const auto* const password = request.find(password_key);

    if (nullptr == password || password->is_null()) {
        return nullopt;
    }

    if (!password->is_string()) {
        throw invalid_argument("A build's \"" + string(password_key) + "\" must be a string");
    }

    return password->string();
}

} // namespace

namespace protocol {

BuildRequest BuildRequest::parse(string_view text) {
    // Json takes any bytes in a string, but no answer could name such a
    // directory.
    if (!Converter::is_utf8(text)) {
        throw invalid_argument("A build must be text in UTF-8");
    }

    const auto request = Json::parse(text);

    return BuildRequest(directory_of(request), password_of(request));
}

BuildRequest::BuildRequest(LocalPath directory, optional<string> password)
    : m_directory(std::move(directory))
    , m_password(std::move(password)) {
    if (root == m_directory.to_string()) {
        throw invalid_argument("A directory to build must not be the root, "
                               "which has nothing beside it");
    }

    if (m_password && m_password->empty()) {
        throw invalid_argument("A password must not be empty; leave it out for none");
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
