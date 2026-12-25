#include "BundleReadHandler.hpp"

#include <cstdint>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

#include "bundle/Bundle.hpp"
#include "bundle/EntryPath.hpp"
#include "bundle/FileReader.hpp"
#include "bundle/Layers.hpp"
#include "bundle/Reader.hpp"
#include "http/MediaTypes.hpp"
#include "http/Problem.hpp"
#include "http/Request.hpp"
#include "http/Response.hpp"
#include "http/ResponseCode.hpp"
#include "http/Url.hpp"
#include "logger/Logger.hpp"
#include "storage/Arrivals.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"
#include "types/Constants.hpp"
#include "types/Json.hpp"
#include "web/BundlePaths.hpp"
#include "web/ConnectionInfo.hpp"

using bundle::Bundle;
using bundle::EntryPath;
using bundle::FileReader;
using bundle::Layers;
using bundle::Reader;
using http::MediaTypes;
using http::Problem;
using http::Request;
using http::Response;
using http::Url;
using std::invalid_argument;
using std::logic_error;
using std::nullopt;
using std::optional;
using std::string;
using std::string_view;
using storage::Arrivals;
using storage::IDataSource;
using storage::Identifier;
using types::data_path_prefix;
using types::Json;
using web::BundlePaths;
using web::ConnectionInfo;

namespace {

using Entries = Layers::Entries;
using Status = http::ResponseCode::Status;

constexpr char separator = '/';

// MARK: Paths

// A request's path, as sent, in two parts.
struct RequestPath {
    string_view bundle; // "{algorithm}/{hash}"
    string_view entry;  // What follows it, and the "/" after it
};

// What request names, when its path is /data/{algorithm}/{hash}/{path}.
optional<RequestPath> request_path(const Request& request) {
    const auto path = request.path();

    if (path.substr(0, data_path_prefix.size()) != data_path_prefix) {
        return nullopt;
    }

    const auto rest = path.substr(data_path_prefix.size());
    const auto algorithm_end = rest.find(separator);

    if (string_view::npos == algorithm_end) {
        return nullopt;
    }

    const auto hash_end = rest.find(separator, algorithm_end + 1);

    if (string_view::npos == hash_end) {
        return nullopt;
    }

    return RequestPath{rest.substr(0, hash_end), rest.substr(hash_end + 1)};
}

// The bundle text, "{algorithm}/{hash}", names, or none when it names none that
// is valid, having answered 400 saying why (HttpApi §5.4).
optional<Identifier> bundle_id(string_view text, Response& response) {
    try {
        return Identifier::parse(text);
    } catch (const invalid_argument& error) {
        lDebug << "Refused to read into" << text << ":" << error.what();
        Problem(Problem::Type::InvalidContentAddress, Status::BadRequest, error.what())
            .answer(response);
        return nullopt;
    }
}

// The path in a bundle that text names, percent-encoded, the root's being
// empty, or none when no bundle can hold it. A "/" at its end adds nothing.
optional<string> entry_path(string_view text) {
    auto path = Url::decode(text, Url::EncodeContext::UriComponent);

    if (!path.empty() && separator == path.back()) {
        path.pop_back();
    }

    if (path.empty()) {
        return path;
    }

    try {
        return EntryPath::parse(path).to_string();
    } catch (const invalid_argument&) {
        // Not a path an entry may have: none.
        return nullopt;
    }
}

// The first of entries that may be beneath directory, the root being empty.
// Those beneath it are together, and none is before "\x01", as no path has a
// NUL.
Entries::const_iterator first_beneath(const Entries& entries, const string& directory) {
    if (directory.empty()) {
        return entries.begin();
    }

    return entries.lower_bound(EntryPath::parse(directory + separator + '\x01'));
}

// What path is from directory, or none when it is not beneath it.
optional<string_view> path_from(const string& directory, string_view path) {
    if (directory.empty()) {
        return path;
    }

    if (path.size() <= directory.size() || separator != path.at(directory.size())
        || path.substr(0, directory.size()) != directory) {
        return nullopt;
    }

    return path.substr(directory.size() + 1);
}

// MARK: Answers

// Answers 400 for what the node cannot read as a bundle, or as a file of one,
// saying why.
void answer_unusable(const Identifier& bundle, const string& why, Response& response) {
    lDebug << "Cannot read into" << bundle.to_string() + ":" << why;
    Problem(Problem::Type::UnusableBundle, Status::BadRequest, why).answer(response);
}

void answer_nothing_there(Response& response) {
    Problem(Status::NotFound, "The bundle holds nothing at this path.").answer(response);
}

// Answers 302, naming path in bundle.
void answer_moved(const Identifier& bundle, const string& path, Response& response) {
    Url location;

    location.set_path(string(data_path_prefix) + bundle.to_string() + separator + path);
    response.set_status_code(Status::Found);
    response.headers().set("Location", location.to_string());
}

// How a listing describes entry, called name.
Json described(const Bundle::Entry& entry, const string& name) {
    constexpr auto most_size = static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());
    Json::Object members;

    if (const auto* file = std::get_if<Bundle::File>(&entry)) {
        const auto size = file->size();

        // Sizes may add up to more than a JSON integer is read as.
        if (size && *size <= most_size) {
            members["size"] = static_cast<std::int64_t>(*size);
        }

        members["type"] = "file";
        members["content_type"] = MediaTypes::for_file(name, file->metadata().content_type);
        return members;
    }

    if (const auto* link = std::get_if<Bundle::Symlink>(&entry)) {
        members["type"] = "symlink";
        members["target"] = link->target();
        return members;
    }

    if (std::holds_alternative<Bundle::DirectoryMarker>(entry)) {
        members["type"] = "directory";
        return members;
    }

    throw logic_error("An entry of no known kind cannot be listed: " + name);
}

// Answers with what is in directory, one level deep, by name.
void answer_listing(const Entries& entries, const string& directory, Response& response) {
    Json::Object listed;

    for (auto entry = first_beneath(entries, directory); entry != entries.end(); ++entry) {
        const auto path = path_from(directory, entry->first.to_string());

        if (!path) {
            break;
        }

        const auto name_end = path->find(separator);
        const string name(path->substr(0, name_end));

        // An entry comes before those beneath it, so what it is stands.
        listed.try_emplace(name, string_view::npos == name_end
                                     ? described(entry->second, name)
                                     : described(Bundle::DirectoryMarker{}, name));
    }

    Json::Object body;

    body["entries"] = std::move(listed);
    response.set_status_code(Status::Ok);
    response.headers().set("Content-Type", string(types::json_content_type));
    response.set_body(Json(std::move(body)).dump());
}

} // namespace

namespace api {

BundleReadHandler::BundleReadHandler(IDataSource::Ptr store, Arrivals& arrivals,
                                     Reader::Limits limits, const FileReader::Settings& parts)
    : m_paths(std::move(store), arrivals, limits, parts) {}

void BundleReadHandler::operator()(const Request& request, Response& response,
                                   ConnectionInfo& connection) {
    _answer(request, response, connection);

    auto& headers = response.headers();

    // Anyone may name a bundle, and it may hold a page, whose scripts must not
    // run as the node's own pages' do (HttpApi §12.1).
    headers.set("Content-Security-Policy", "sandbox");
    headers.set("X-Content-Type-Options", "nosniff");

    // What an id names never changes (HttpApi §20).
    if (!response.code().is_error()) {
        headers.set("Cache-Control", "public, max-age=31536000, immutable");
    }
}

void BundleReadHandler::_answer(const Request& request, Response& response,
                                ConnectionInfo& connection) {
    const auto target = _target_of(request, response);

    if (!target) {
        return;
    }

    try {
        const auto contents = m_paths.contents(target->bundle, target->deadline, response);

        if (contents) {
            _answer_contents(*contents, *target, request, response, connection);
        }
    } catch (const BundlePaths::Unusable& error) {
        answer_unusable(target->bundle, error.what(), response);
    }
}

// What request asks for, or none when it names nothing there can be, or may
// not be asked, having answered why.
optional<BundleReadHandler::Target> BundleReadHandler::_target_of(const Request& request,
                                                                  Response& response) const {
    const auto named = request_path(request);

    if (!named) {
        Problem::answer_not_found(response);
        return nullopt;
    }

    if ("HEAD" != request.method() && "GET" != request.method()) {
        Problem::answer_method_not_allowed(request, "GET, HEAD", response);
        return nullopt;
    }

    auto bundle = bundle_id(named->bundle, response);

    if (!bundle) {
        return nullopt;
    }

    auto path = entry_path(named->entry);

    if (!path) {
        answer_nothing_there(response);
        return nullopt;
    }

    return Target{*std::move(bundle), *std::move(path), m_paths.deadline_from_now()};
}

void BundleReadHandler::_answer_contents(const Reader::Contents& contents, const Target& target,
                                         const Request& request, Response& response,
                                         ConnectionInfo& connection) const {
    if (const auto* entries = std::get_if<Entries>(&contents)) {
        _answer_entry(*entries, target, request, response, connection);
        return;
    }

    if (const auto* file = std::get_if<Bundle::File>(&contents)) {
        if (target.path.empty()) {
            m_paths.answer_file(*file, target.path, request, target.deadline, response,
                                connection);
        } else {
            answer_nothing_there(response);
        }

        return;
    }

    if (std::holds_alternative<Bundle::PasswordProtected>(contents)) {
        Problem(Status::Forbidden, "The bundle is password-protected, and is not read into.")
            .answer(response);
        return;
    }

    throw logic_error("A bundle of no known kind cannot be read into: "
                      + target.bundle.to_string());
}

// Answers with what is at the target's path among a directory's entries. What
// is reached through a symlink is read at its own path alone.
void BundleReadHandler::_answer_entry(const Entries& entries, const Target& target,
                                      const Request& request, Response& response,
                                      ConnectionInfo& connection) const {
    const auto place = BundlePaths::place_of(entries, target.path);

    if (!place) {
        answer_nothing_there(response);
        return;
    }

    if (place->path != target.path) {
        const auto is_directory = nullptr == place->file && !place->path.empty();

        answer_moved(target.bundle, is_directory ? place->path + separator : place->path,
                     response);
        return;
    }

    if (nullptr == place->file) {
        answer_listing(entries, place->path, response);
        return;
    }

    m_paths.answer_file(*place->file, place->path, request, target.deadline, response, connection);
}

} // namespace api
