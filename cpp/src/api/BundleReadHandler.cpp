#include "BundleReadHandler.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

#include "bundle/Bundle.hpp"
#include "bundle/EntryPath.hpp"
#include "bundle/FileReader.hpp"
#include "bundle/Layers.hpp"
#include "bundle/Reader.hpp"
#include "http/ByteRange.hpp"
#include "http/MediaTypes.hpp"
#include "http/Problem.hpp"
#include "http/Request.hpp"
#include "http/Response.hpp"
#include "http/ResponseCode.hpp"
#include "http/Url.hpp"
#include "logger/Logger.hpp"
#include "msg/Channel.hpp"
#include "storage/Arrivals.hpp"
#include "storage/DataNotFound.hpp"
#include "storage/DataRequested.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"
#include "types/Constants.hpp"
#include "types/Json.hpp"
#include "web/ConnectionInfo.hpp"

using bundle::Bundle;
using bundle::EntryPath;
using bundle::FileReader;
using bundle::Layers;
using bundle::Reader;
using http::ByteRange;
using http::MediaTypes;
using http::Problem;
using http::Request;
using http::Response;
using http::Url;
using msg::Channel;
using std::invalid_argument;
using std::logic_error;
using std::make_unique;
using std::nullopt;
using std::optional;
using std::runtime_error;
using std::size_t;
using std::string;
using std::string_view;
using std::system_error;
using std::unique_ptr;
using std::vector;
using storage::Arrivals;
using storage::DataNotFound;
using storage::DataRequested;
using storage::IDataSource;
using storage::Identifier;
using types::data_path_prefix;
using types::Json;
using web::ConnectionInfo;

namespace {

using Entries = Layers::Entries;
using Status = http::ResponseCode::Status;

constexpr char separator = '/';

// So that a node set to ask again at once does not ask without rest, as
// FileReader holds itself to.
constexpr FileReader::Milliseconds shortest_retry_ms(250);

// parts, asking again no sooner than it may. Throws invalid_argument for a
// negative time.
FileReader::Settings checked(FileReader::Settings parts) {
    if (parts.part_wait_ms.count() < 0 || parts.retry_after_ms.count() < 0) {
        throw invalid_argument("The time to wait for what a bundle lacks, and to ask again for "
                               "it, must not be negative");
    }

    return parts;
}

// The value of request's field name, or none when it has none.
optional<string> field_of(const Request& request, string_view name) {
    const auto value = request.headers().get(name);

    return value ? optional<string>(*value) : nullopt;
}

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

// Whether entries has any beneath path. A bundle need not list a directory
// that others are in (BundleSpecification §3.1).
bool leads_on(const Entries& entries, const string& path) {
    const auto first = first_beneath(entries, path);

    return first != entries.end() && path_from(path, first->first.to_string());
}

// The file at path, the root's being empty, or null when there is none.
const Bundle::File* file_at(const Entries& entries, const string& path) {
    const auto entry = path.empty() ? entries.end() : entries.find(EntryPath::parse(path));

    return entry == entries.end() ? nullptr : std::get_if<Bundle::File>(&entry->second);
}

// Follows a path through a directory bundle's entries as POSIX does: a
// symlink's target is from the directory the link is in, and ".." climbs from
// wherever the path has got to (BundleSpecification §3.1).
class Walk {
public:
    // Each must outlive this.
    Walk(const Entries& entries, string_view path)
        : m_entries(&entries) {
        _add(path);
    }

    // The path of the file or directory it leads to, by way of no symlink, the
    // root's being empty. None when it leads to neither, climbs out of the
    // bundle, or follows too many symlinks.
    [[nodiscard]] optional<string> reached() {
        while (!m_pending.empty()) {
            const auto segment = m_pending.back();
            m_pending.pop_back();

            if (!_follow(segment)) {
                return nullopt;
            }
        }

        return m_reached;
    }

private:
    // As Linux's MAXSYMLINKS and PATH_MAX, so that no bundle can have a
    // request followed without end.
    static constexpr size_t max_links = 40;
    static constexpr size_t max_target_size = 4'096;

    const Entries* m_entries;
    vector<string_view> m_pending; // Segments, the next to follow last
    string m_reached;
    size_t m_links = 0;

    void _add(string_view path) {
        auto segment_start = path.rfind(separator);

        while (string_view::npos != segment_start) {
            m_pending.push_back(path.substr(segment_start + 1));
            path = path.substr(0, segment_start);
            segment_start = path.rfind(separator);
        }

        m_pending.push_back(path);
    }

    // Whether segment leads anywhere.
    [[nodiscard]] bool _follow(string_view segment) {
        if (segment.empty() || "." == segment) {
            return true;
        }

        if (".." == segment) {
            return _climb();
        }

        const auto directory_size = m_reached.size();

        if (!m_reached.empty()) {
            m_reached += separator;
        }

        m_reached += segment;

        const auto entry = m_entries->find(EntryPath::parse(m_reached));

        if (entry == m_entries->end()) {
            return leads_on(*m_entries, m_reached);
        }

        const auto* const link = std::get_if<Bundle::Symlink>(&entry->second);

        if (nullptr != link) {
            m_reached.resize(directory_size);
            return _follow_link(link->target());
        }

        // A path that goes on past a file leads nowhere.
        return m_pending.empty() || !std::holds_alternative<Bundle::File>(entry->second);
    }

    [[nodiscard]] bool _climb() {
        if (m_reached.empty()) {
            return false;
        }

        const auto parent_end = m_reached.rfind(separator);

        m_reached.resize(string::npos == parent_end ? 0 : parent_end);
        return true;
    }

    [[nodiscard]] bool _follow_link(const string& target) {
        ++m_links;

        if (m_links > max_links || target.size() > max_target_size) {
            return false;
        }

        _add(target);
        return true;
    }
};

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

// The ETag of file (HttpApi §19), or none when its bundle records no hash of
// all of it. Throws invalid_argument for a hash the node cannot check, which
// may be any text.
optional<string> entity_tag_of(const Bundle::File& file) {
    const auto& whole_hash = file.metadata().whole_hash;

    if (!whole_hash) {
        return nullopt;
    }

    const Identifier identifier(whole_hash->algorithm, whole_hash->hash);

    return "\"" + identifier.algorithm() + "-" + identifier.hash() + "\"";
}

// Says in response how file is sent a range at a time (HttpApi §19). A range
// of one that does not record its parts' sizes cannot be found.
void offer_ranges(const Bundle::File& file, const optional<string>& entity_tag,
                  Response& response) {
    auto& headers = response.headers();

    headers.set("Accept-Ranges", file.sizes() ? string(ByteRange::unit) : "none");

    if (entity_tag) {
        headers.set("ETag", *entity_tag);
    }
}

// Answers 416 for a range that holds none of a file's bytes.
void answer_unsatisfiable(const ByteRange& range, Response& response) {
    Problem(Status::RangeNotSatisfiable, "The range asked for holds none of the file's "
                                             + std::to_string(range.file_size()) + " bytes.")
        .answer(response);
    response.headers().set("Content-Range", range.content_range());
}

// Answers for file, at path, whose bytes are sent as they are read: 206 for a
// range of them, and 200 for them all.
void answer_sent(const Bundle::File& file, const string& path, const optional<ByteRange>& range,
                 Response& response) {
    auto& headers = response.headers();

    response.set_status_code(range ? Status::PartialContent : Status::Ok);
    headers.set("Content-Type", MediaTypes::for_file(path, file.metadata().content_type));

    if (range) {
        headers.set("Content-Range", range->content_range());
    }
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
    : m_store(std::move(store))
    , m_arrivals(&arrivals)
    , m_parts(checked(parts))
    , m_reader(m_store, limits) {}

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

    // So that the bundle is not let go of while it is read.
    Channel::post(DataRequested::name, DataRequested{target->bundle});

    Reader::ContentsPtr contents;

    try {
        contents = _await_contents(*target);
    } catch (const invalid_argument& error) {
        answer_unusable(target->bundle, error.what(), response);
        return;
    }

    if (!contents) {
        Problem::answer_unavailable("The bundle is not all stored here yet; it is being looked "
                                    "for.",
                                    m_parts.retry_after_ms, response);
        return;
    }

    _answer_contents(*contents, *target, response, connection);
}

// What request asks for, or none when it names nothing there can be, or may
// not be asked, having answered why.
optional<BundleReadHandler::Target> BundleReadHandler::_target_of(const Request& request,
                                                                  Response& response) const {
    const auto named = request_path(request);
    const auto is_http_head_request = "HEAD" == request.method();

    if (!named) {
        Problem::answer_not_found(response);
        return nullopt;
    }

    if (!is_http_head_request && "GET" != request.method()) {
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

    return Target{
        *std::move(bundle),
        *std::move(path),
        is_http_head_request,
        Clock::now() + m_parts.part_wait_ms,
        field_of(request, ByteRange::field_name),
        field_of(request, "If-Range"),
    };
}

// What the bundle holds, once the store has all of it, or null when it does
// not by the deadline, or the node is stopping. Throws invalid_argument for
// what the node cannot read as a bundle.
Reader::ContentsPtr BundleReadHandler::_await_contents(const Target& target) {
    auto result = m_reader.read(target.bundle);

    while (const auto* missing = std::get_if<Reader::Missing>(&result)) {
        if (!_await(*missing, target.deadline)) {
            return nullptr;
        }

        // An extension that came may name others.
        result = m_reader.read(target.bundle);
    }

    return std::get<Reader::ContentsPtr>(std::move(result));
}

// Has the node look for each of missing, and waits for them. Whether to look
// in the store again comes back: when they are all there, or it is time to ask
// for them again, but not past deadline, nor once the node is stopping.
bool BundleReadHandler::_await(const Reader::Missing& missing, Clock::time_point deadline) {
    const auto ask_again = Clock::now() + std::max(m_parts.retry_after_ms, shortest_retry_ms);
    const auto until = std::min(deadline, ask_again);

    for (const auto& identifier : missing) {
        Channel::post(DataNotFound::name, DataNotFound{identifier});
    }

    const auto all_came =
        std::all_of(missing.begin(), missing.end(), [this, until](const Identifier& identifier) {
        return m_arrivals->await(identifier, until, [this, &identifier] {
            return m_store->get(identifier).has_value();
        });
    });
    const auto now = Clock::now();

    // A wait cut short is one the arrivals were stopped in.
    return all_came || (now >= until && now < deadline);
}

void BundleReadHandler::_answer_contents(const Reader::Contents& contents, const Target& target,
                                         Response& response, ConnectionInfo& connection) {
    if (const auto* entries = std::get_if<Entries>(&contents)) {
        _answer_entry(*entries, target, response, connection);
        return;
    }

    if (const auto* file = std::get_if<Bundle::File>(&contents)) {
        if (target.path.empty()) {
            _answer_file(*file, target, response, connection);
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
                                      Response& response, ConnectionInfo& connection) {
    const auto reached = Walk(entries, target.path).reached();

    if (!reached) {
        answer_nothing_there(response);
        return;
    }

    const auto* const file = file_at(entries, *reached);

    if (*reached != target.path) {
        const auto is_directory = nullptr == file && !reached->empty();

        answer_moved(target.bundle, is_directory ? *reached + separator : *reached, response);
        return;
    }

    if (nullptr == file) {
        answer_listing(entries, *reached, response);
        return;
    }

    _answer_file(*file, target, response, connection);
}

// Has the connection send file, or the range of it asked for, as it is read,
// once the first part sent is here.
void BundleReadHandler::_answer_file(const Bundle::File& file, const Target& target,
                                     Response& response, ConnectionInfo& connection) {
    optional<string> entity_tag;

    try {
        entity_tag = entity_tag_of(file);
    } catch (const invalid_argument& error) {
        answer_unusable(target.bundle, error.what(), response);
        return;
    }

    const auto range = _range_of(file, entity_tag, target);

    if (range && !range->is_satisfiable()) {
        answer_unsatisfiable(*range, response);
        offer_ranges(file, entity_tag, response);
        return;
    }

    auto reader = _open(file, range, target, response);

    if (!reader) {
        return;
    }

    // A file of no parts holds nothing, whether or not that is recorded.
    const auto size = file.parts().empty() ? optional<std::uint64_t>(0) : reader->size();

    if (!size) {
        answer_unusable(target.bundle,
                        "The file's bundle does not record its size, which the node needs to "
                        "send it",
                        response);
        return;
    }

    answer_sent(file, target.path, range, response);
    offer_ranges(file, entity_tag, response);
    connection.send_body(std::move(reader), static_cast<size_t>(*size));
}

// The range of file the target's request asks for, or none for all of it: of
// a file whose parts' sizes are recorded, for a GET alone (RFC 9110 §14.2),
// and only when any If-Range is the file's entity_tag (HttpApi §19).
optional<ByteRange> BundleReadHandler::_range_of(const Bundle::File& file,
                                                 const optional<string>& entity_tag,
                                                 const Target& target) {
    const auto size = file.size();

    if (!target.range || target.is_http_head_request || !file.sizes() || !size) {
        return nullopt;
    }

    if (target.if_range && target.if_range != entity_tag) {
        return nullopt;
    }

    auto range = ByteRange::parse(*target.range, *size);

    if (!range) {
        lDebug << "Sent all of a file, ignoring the range asked for:" << *target.range;
    }

    return range;
}

// What reads file, or range of it, to be sent, once the first part it needs is
// here, or null when it cannot be read, or not yet, having answered why.
unique_ptr<FileReader> BundleReadHandler::_open(const Bundle::File& file,
                                                const optional<ByteRange>& range,
                                                const Target& target, Response& response) const {
    optional<FileReader::Span> span;

    if (range) {
        span = FileReader::Span{range->start(), range->start() + range->size()};
    }

    try {
        auto reader = make_unique<FileReader>(file, span, m_store, *m_arrivals, m_parts);

        // A HEAD sends no part, so it waits for none.
        if (target.is_http_head_request || reader->begin(target.deadline)) {
            return reader;
        }

        Problem::answer_unavailable("The file's parts are not all stored here yet; they are "
                                    "being looked for.",
                                    m_parts.retry_after_ms, response);
    } catch (const invalid_argument& error) {
        answer_unusable(target.bundle, error.what(), response);
    } catch (const system_error&) {
        // The store failed, whatever the bundle is.
        throw;
    } catch (const runtime_error& error) {
        answer_unusable(target.bundle, error.what(), response);
    }

    return nullptr;
}

} // namespace api
