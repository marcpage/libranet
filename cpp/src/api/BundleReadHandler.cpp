#include "BundleReadHandler.hpp"

#include <algorithm>
#include <cstddef>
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
#include "bundle/PartPath.hpp"
#include "bundle/Reader.hpp"
#include "http/ApiPaths.hpp"
#include "http/HeaderNames.hpp"
#include "http/MediaTypes.hpp"
#include "http/Methods.hpp"
#include "http/Problem.hpp"
#include "http/Request.hpp"
#include "http/Response.hpp"
#include "http/ResponseCode.hpp"
#include "http/Url.hpp"
#include "logger/Logger.hpp"
#include "storage/Arrivals.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"
#include "types/Json.hpp"
#include "web/BundlePaths.hpp"
#include "web/ConnectionInfo.hpp"

using bundle::Bundle;
using bundle::EntryPath;
using bundle::FileReader;
using bundle::Layers;
using bundle::PartPath;
using bundle::Reader;
using http::cache_control_header;
using http::content_security_policy_header;
using http::data_path_prefix;
using http::get_method;
using http::head_method;
using http::json_content_type;
using http::location_header;
using http::MediaTypes;
using http::Problem;
using http::Request;
using http::Response;
using http::ResponseCode;
using http::Url;
using http::x_content_type_options_header;
using std::get_if;
using std::holds_alternative;
using std::int64_t;
using std::invalid_argument;
using std::logic_error;
using std::min;
using std::nullopt;
using std::numeric_limits;
using std::optional;
using std::size_t;
using std::string;
using std::string_view;
using std::uint64_t;
using std::visit;
using storage::Arrivals;
using storage::IDataSource;
using storage::Identifier;
using types::Json;
using web::BundlePaths;
using web::ConnectionInfo;

namespace {

// What a request asks for.
struct Target {
    Reader::Name bundle;
    string path; // Empty for the bundle's root
    // When it stops waiting for what is lacked
    BundlePaths::Clock::time_point deadline;
};

using Entries = Layers::Entries;
using Status = ResponseCode::Status;

constexpr char separator = '/';

// MARK: Paths

// A request's path, as sent, in its parts.
struct RequestPath {
    string_view identifier; // "{algorithm}/{hash}"
    string_view key;        // "{cipher}/{key}", or empty for a bundle stored as it is
    string_view entry;      // What follows them, and the "/" after them
};

// How much of text, what follows an identifier, is the "{cipher}/{key}" of a
// bundle stored encrypted: none, unless it starts with a cipher the node
// reads, as written, and a key that is not empty (HttpApi §12.1).
size_t key_size(string_view text) {
    const auto cipher_end = text.find(separator);

    if (string_view::npos == cipher_end || !PartPath::is_cipher(text.substr(0, cipher_end))) {
        return 0;
    }

    const auto key_start = cipher_end + 1;
    const auto key_end = min(text.find(separator, key_start), text.size());

    return key_start == key_end ? 0 : key_end;
}

// What request names, when its path is /data/{algorithm}/{hash}/{path}, or
// /data/{algorithm}/{hash}/{cipher}/{key}, whether or not a path follows it.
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

    const auto identifier = rest.substr(0, hash_end);
    const auto after = rest.substr(hash_end + 1);
    const auto key = after.substr(0, key_size(after));

    if (key.empty()) {
        return RequestPath{identifier, key, after};
    }

    return RequestPath{identifier, key, after.substr(min(key.size() + 1, after.size()))};
}

// The bundle path names, or none when it names none that is valid, having
// answered 400 saying why (HttpApi §5.4). Its key is not logged, since it is
// what keeps the bundle unread.
optional<Reader::Name> bundle_name(const RequestPath& path, Response& response) {
    try {
        if (path.key.empty()) {
            return Identifier::parse(path.identifier);
        }

        return PartPath::parse(string(path.identifier) + separator + string(path.key));
    } catch (const invalid_argument& error) {
        lDebug << "Refused to read into" << path.identifier << ":" << error.what();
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
void answer_unusable(const Reader::Name& bundle, const string& why, Response& response) {
    lDebug << "Cannot read into" << Reader::identifier_of(bundle).to_string() + ":" << why;
    Problem(Problem::Type::UnusableBundle, Status::BadRequest, why).answer(response);
}

void answer_nothing_there(Response& response) {
    Problem(Status::NotFound, "The bundle holds nothing at this path.").answer(response);
}

// Answers 302, naming path in bundle, with the bundle's key if it has one. The
// bundle's name is not percent-encoded, as the ":" before an IV would be,
// since its cipher is read as written (HttpApi §12.1).
void answer_moved(const Reader::Name& bundle, const string& path, Response& response) {
    const auto name = visit([](const auto& named) { return named.to_string(); }, bundle);
    Url location;

    location.set_path(path);
    response.set_status_code(Status::Found);
    response.headers().set(location_header, string(data_path_prefix) + name + separator
                                                + location.to_string());
}

// How a listing describes entry, called name.
Json described(const Bundle::Entry& entry, const string& name) {
    constexpr auto most_size = static_cast<uint64_t>(numeric_limits<int64_t>::max());
    Json::Object members;

    if (const auto* file = get_if<Bundle::File>(&entry)) {
        const auto size = file->size();

        // Sizes may add up to more than a JSON integer is read as.
        if (size && *size <= most_size) {
            members["size"] = static_cast<int64_t>(*size);
        }

        members["type"] = "file";
        members["content_type"] = MediaTypes::for_file(name, file->metadata().content_type);
        return members;
    }

    if (const auto* link = get_if<Bundle::Symlink>(&entry)) {
        members["type"] = "symlink";
        members["target"] = link->target();
        return members;
    }

    if (holds_alternative<Bundle::DirectoryMarker>(entry)) {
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
    response.answer(Status::Ok, json_content_type, Json(std::move(body)).to_string());
}

// What request asks for, or none when it names nothing there can be, or may
// not be asked, having answered why.
optional<Target> target_of(const BundlePaths& paths, const Request& request,
                           Response& response) {
    const auto named = request_path(request);

    if (!named) {
        Problem::answer_not_found(response);
        return nullopt;
    }

    if (head_method != request.method() && get_method != request.method()) {
        Problem::answer_method_not_allowed(request, {get_method, head_method}, response);
        return nullopt;
    }

    auto bundle = bundle_name(*named, response);

    if (!bundle) {
        return nullopt;
    }

    auto path = entry_path(named->entry);

    if (!path) {
        answer_nothing_there(response);
        return nullopt;
    }

    return Target{*std::move(bundle), *std::move(path), paths.deadline_from_now()};
}

// Answers with what is at the target's path among a directory's entries. What
// is reached through a symlink is read at its own path alone.
void answer_entry(const BundlePaths& paths, const Entries& entries, const Target& target,
                  const Request& request, Response& response, ConnectionInfo& connection) {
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

    paths.answer_file(*place->file, place->path, request, target.deadline, response, connection);
}

void answer_contents(const BundlePaths& paths, const Reader::Contents& contents,
                     const Target& target, const Request& request, Response& response,
                     ConnectionInfo& connection) {
    if (const auto* entries = get_if<Entries>(&contents)) {
        answer_entry(paths, *entries, target, request, response, connection);
        return;
    }

    if (const auto* file = get_if<Bundle::File>(&contents)) {
        if (target.path.empty()) {
            paths.answer_file(*file, target.path, request, target.deadline, response,
                              connection);
        } else {
            answer_nothing_there(response);
        }

        return;
    }

    if (holds_alternative<Bundle::PasswordProtected>(contents)) {
        Problem(Status::Forbidden, "The bundle is password-protected, and is not read into.")
            .answer(response);
        return;
    }

    throw logic_error("A bundle of no known kind cannot be read into: "
                      + Reader::identifier_of(target.bundle).to_string());
}

void answer_request(BundlePaths& paths, const Request& request, Response& response,
                    ConnectionInfo& connection) {
    const auto target = target_of(paths, request, response);

    if (!target) {
        return;
    }

    try {
        const auto contents = paths.contents(target->bundle, target->deadline, response);

        if (contents) {
            answer_contents(paths, *contents, *target, request, response, connection);
        }
    } catch (const BundlePaths::Unusable& error) {
        answer_unusable(target->bundle, error.what(), response);
    }
}

} // namespace

namespace api {

BundleReadHandler::BundleReadHandler(IDataSource::Ptr store, Arrivals& arrivals,
                                     Reader::Limits limits, const FileReader::Settings& parts)
    : m_paths(std::move(store), arrivals, limits, parts) {}

void BundleReadHandler::operator()(const Request& request, Response& response,
                                   ConnectionInfo& connection) {
    answer_request(m_paths, request, response, connection);

    auto& headers = response.headers();

    // Anyone may name a bundle, and it may hold a page, whose scripts must not
    // run as the node's own pages' do (HttpApi §12.1).
    headers.set(content_security_policy_header, "sandbox");
    headers.set(x_content_type_options_header, "nosniff");

    // What an id names never changes (HttpApi §20).
    if (!response.code().is_error()) {
        headers.set(cache_control_header, "public, max-age=31536000, immutable");
    }
}

} // namespace api
