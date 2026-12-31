#include "Handler.hpp"

#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

#include "Registry.hpp"
#include "bundle/Bundle.hpp"
#include "bundle/EntryPath.hpp"
#include "bundle/FileReader.hpp"
#include "bundle/Layers.hpp"
#include "bundle/Reader.hpp"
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
#include "types/Converter.hpp"
#include "web/BundlePaths.hpp"
#include "web/ConnectionInfo.hpp"
#include "web/Refusals.hpp"

using app::Handler;
using app::Registry;
using bundle::Bundle;
using bundle::EntryPath;
using bundle::FileReader;
using bundle::Layers;
using bundle::Reader;
using http::get_method;
using http::head_method;
using http::Problem;
using http::Request;
using http::Response;
using http::ResponseCode;
using http::Url;
using std::get_if;
using std::holds_alternative;
using std::logic_error;
using std::nullopt;
using std::optional;
using std::string;
using std::string_view;
using storage::Arrivals;
using storage::IDataSource;
using storage::Identifier;
using types::Converter;
using web::BundlePaths;
using web::ConnectionInfo;
using web::Refusals;

namespace {

// What a request asks for.
struct Target {
    Identifier bundle;
    string root; // The path its application is served at, as "/movie/"
    string path; // In the bundle, and never empty
    // When it stops waiting for what is lacked
    BundlePaths::Clock::time_point deadline;
};

using Status = ResponseCode::Status;

constexpr char separator = '/';

// HttpApi §13: a bundle has no field yet to name another.
constexpr string_view default_file = "index.html";

// The path in a bundle of the file at rest, what follows an application's name
// in a path, or none when no bundle can hold it.
optional<string> entry_path(string_view rest) {
    string path(rest.substr(1));

    if (path.empty() || separator == path.back()) {
        path += default_file;
    }

    const auto entry = EntryPath::try_parse(path);

    return entry ? optional(entry->to_string()) : nullopt;
}

void answer_no_file(Response& response) {
    Problem(Status::NotFound, "No application has a file at this path.").answer(response);
}

// Answers 500 for an application whose bundle, or a file of it, the node
// cannot read, saying why.
void answer_unusable(const Request& request, const string& why, Response& response) {
    lWarn << "Cannot serve" << request.path() << "from its application's bundle:" << why;
    Problem(Problem::Type::UnusableBundle, Status::InternalServerError, why).answer(response);
}

// Answers 500 when the registry cannot be read. Any client may ask on the main
// port, so only on /config's does the answer say why, which names the file.
void answer_unreadable(Handler::Serves serves, const Registry::Unreadable& error,
                       const Request& request, const ConnectionInfo& connection,
                       Response& response) {
    lErr << "Could not answer" << Refusals::description_of(request, connection) << error.what();
    Problem(Status::InternalServerError, Handler::Serves::Config == serves
                                             ? error.what()
                                             : "The application registry cannot be read.")
        .answer(response);
}

// Where path, percent-decoded, leads among the applications of registry that
// serves says.
optional<Registry::Place> place_of(const Registry& registry, Handler::Serves serves,
                                   string_view path) {
    // No application is served at a path that is not UTF-8.
    if (!Converter::is_utf8(path)) {
        return nullopt;
    }

    return Handler::Serves::Config == serves ? registry.config_place_of(path)
                                             : registry.place_of(path);
}

// The file request asks for, or none when it names none there can be, or may
// not be asked, having answered why.
optional<Target> target_of(const Registry& registry, Handler::Serves serves,
                           const BundlePaths& paths, const Request& request,
                           Response& response) {
    const auto path = Url::decode(request.path(), Url::EncodeContext::UriComponent);
    const auto place = place_of(registry, serves, path);

    if (!place) {
        answer_no_file(response);
        return nullopt;
    }

    if (get_method != request.method() && head_method != request.method()) {
        Problem::answer_method_not_allowed(request, {get_method, head_method}, response);
        return nullopt;
    }

    // The application's name as request spells it, and nothing for the root's.
    auto root = path.substr(0, path.size() - place->path.size()) + separator;

    if (place->path.empty()) {
        BundlePaths::answer_moved(root, response);
        return nullopt;
    }

    auto entry = entry_path(place->path);

    if (!entry) {
        answer_no_file(response);
        return nullopt;
    }

    return Target{
        place->application.bundle,
        std::move(root),
        *std::move(entry),
        paths.deadline_from_now(),
    };
}

// Answers with the file at the target's path among a directory's entries. One
// reached through a symlink is served at its own path alone, and a directory
// at its index's.
void answer_entry(const BundlePaths& paths, const Layers::Entries& entries, const Target& target,
                  const Request& request, Response& response, ConnectionInfo& connection) {
    const auto place = BundlePaths::place_of(entries, target.path);

    if (!place) {
        answer_no_file(response);
        return;
    }

    if (nullptr == place->file) {
        BundlePaths::answer_moved(
            place->path.empty() ? target.root : target.root + place->path + separator, response);
        return;
    }

    if (place->path != target.path) {
        BundlePaths::answer_moved(target.root + place->path, response);
        return;
    }

    paths.answer_file(*place->file, place->path, request, target.deadline, response, connection);
}

void answer_target(BundlePaths& paths, const Target& target, const Request& request,
                   Response& response, ConnectionInfo& connection) {
    const auto contents = paths.contents(target.bundle, target.deadline, response);

    if (!contents) {
        return;
    }

    if (const auto* entries = get_if<Layers::Entries>(contents.get())) {
        answer_entry(paths, *entries, target, request, response, connection);
        return;
    }

    if (holds_alternative<Bundle::File>(*contents)) {
        // Its one file has no path.
        answer_no_file(response);
        return;
    }

    if (holds_alternative<Bundle::PasswordProtected>(*contents)) {
        throw BundlePaths::Unusable("The bundle is password-protected");
    }

    throw logic_error("A bundle of no known kind cannot be served: " + target.bundle.to_string());
}

} // namespace

namespace app {

Handler::Handler(const Registry& registry, IDataSource::Ptr store, Arrivals& arrivals,
                 Reader::Limits limits, const FileReader::Settings& parts, Serves serves)
    : m_registry(&registry)
    , m_paths(std::move(store), arrivals, limits, parts)
    , m_serves(serves) {}

void Handler::operator()(const Request& request, Response& response, ConnectionInfo& connection) {
    optional<Target> target;

    try {
        target = target_of(*m_registry, m_serves, m_paths, request, response);
    } catch (const Registry::Unreadable& error) {
        answer_unreadable(m_serves, error, request, connection, response);
        return;
    }

    if (!target) {
        return;
    }

    try {
        answer_target(m_paths, *target, request, response, connection);
    } catch (const BundlePaths::Unusable& error) {
        answer_unusable(request, error.what(), response);
    }
}

} // namespace app
