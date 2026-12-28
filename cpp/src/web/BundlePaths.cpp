#include "BundlePaths.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

#include "ConnectionInfo.hpp"
#include "bundle/Bundle.hpp"
#include "bundle/EntryPath.hpp"
#include "bundle/FileReader.hpp"
#include "bundle/Layers.hpp"
#include "bundle/Reader.hpp"
#include "http/ByteRange.hpp"
#include "http/HeaderNames.hpp"
#include "http/MediaTypes.hpp"
#include "http/Methods.hpp"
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
#include "types/Check.hpp"

using bundle::Bundle;
using bundle::EntryPath;
using bundle::FileReader;
using bundle::Layers;
using bundle::Reader;
using http::accept_ranges_header;
using http::ByteRange;
using http::content_range_header;
using http::etag_header;
using http::head_method;
using http::if_range_header;
using http::location_header;
using http::MediaTypes;
using http::Problem;
using http::range_header;
using http::Request;
using http::Response;
using http::ResponseCode;
using http::Url;
using msg::Channel;
using std::all_of;
using std::get;
using std::get_if;
using std::holds_alternative;
using std::invalid_argument;
using std::make_unique;
using std::max;
using std::min;
using std::nullopt;
using std::optional;
using std::runtime_error;
using std::size_t;
using std::string;
using std::string_view;
using std::system_error;
using std::to_string;
using std::uint64_t;
using std::unique_ptr;
using std::vector;
using storage::Arrivals;
using storage::DataNotFound;
using storage::DataRequested;
using storage::IDataSource;
using storage::Identifier;
using types::Check;
using web::BundlePaths;
using web::ConnectionInfo;

namespace {

using Entries = Layers::Entries;
using Status = ResponseCode::Status;
using Unusable = BundlePaths::Unusable;

constexpr char separator = '/';

// So that a node set to ask again at once does not ask without rest, as
// FileReader holds itself to.
constexpr FileReader::Milliseconds shortest_retry_ms(250);

// parts, asking again no sooner than it may. Throws invalid_argument for a
// negative time.
FileReader::Settings checked(FileReader::Settings parts) {
    (void)Check::at_least(parts.part_wait_ms, FileReader::Milliseconds::zero(),
                          "network.app_wait_seconds");
    (void)Check::at_least(parts.retry_after_ms, FileReader::Milliseconds::zero(),
                          "network.retry_after_seconds");
    return parts;
}

// The value of request's field name, or none when it has none.
optional<string> field_of(const Request& request, string_view name) {
    const auto value = request.headers().get(name);

    return value ? optional<string>(*value) : nullopt;
}

// MARK: Paths

// Whether entries has any beneath directory. A bundle need not list a
// directory that others are in (BundleSpecification §3.1).
bool leads_on(const Entries& entries, const string& directory) {
    const auto beneath = directory + separator;
    // Those beneath it are together, and none is before this, as no path has a
    // NUL.
    const auto first = entries.lower_bound(EntryPath::parse(beneath + '\x01'));

    return first != entries.end() && 0 == first->first.to_string().rfind(beneath, 0);
}

// The file at path, the root's being empty, or null when there is none.
const Bundle::File* file_at(const Entries& entries, const string& path) {
    const auto entry = path.empty() ? entries.end() : entries.find(EntryPath::parse(path));

    return entry == entries.end() ? nullptr : get_if<Bundle::File>(&entry->second);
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

        const auto* const link = get_if<Bundle::Symlink>(&entry->second);

        if (nullptr != link) {
            m_reached.resize(directory_size);
            return _follow_link(link->target());
        }

        // A path that goes on past a file leads nowhere.
        return m_pending.empty() || !holds_alternative<Bundle::File>(entry->second);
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

// The ETag of file (HttpApi §19), or none when its bundle records no hash of
// all of it. Throws Unusable for a hash the node cannot check, which may be
// any text.
optional<string> entity_tag_of(const Bundle::File& file) {
    const auto& whole_hash = file.metadata().whole_hash;

    if (!whole_hash) {
        return nullopt;
    }

    try {
        const Identifier identifier(whole_hash->algorithm, whole_hash->hash);

        return "\"" + identifier.algorithm() + "-" + identifier.hash() + "\"";
    } catch (const invalid_argument& error) {
        throw Unusable(error.what());
    }
}

// Says in response how file is sent a range at a time (HttpApi §19). A range
// of one that does not record its parts' sizes cannot be found.
void offer_ranges(const Bundle::File& file, const optional<string>& entity_tag,
                  Response& response) {
    auto& headers = response.headers();

    headers.set(accept_ranges_header, file.sizes() ? ByteRange::unit : "none");

    if (entity_tag) {
        headers.set(etag_header, *entity_tag);
    }
}

// Answers 416 for a range that holds none of a file's bytes.
void answer_unsatisfiable(const ByteRange& range, Response& response) {
    Problem(Status::RangeNotSatisfiable, "The range asked for holds none of the file's "
                                             + to_string(range.file_size()) + " bytes.")
        .answer(response);
    response.headers().set(content_range_header, range.content_range());
}

// Answers for file, at path, whose bytes are sent as they are read: 206 for a
// range of them, and 200 for them all.
void answer_sent(const Bundle::File& file, const string& path, const optional<ByteRange>& range,
                 Response& response) {
    response.answer(range ? Status::PartialContent : Status::Ok,
                    MediaTypes::for_file(path, file.metadata().content_type), "");

    if (range) {
        response.headers().set(content_range_header, range->content_range());
    }
}

// Whether the first part reader reads is here by deadline. Throws Unusable for
// one that does not check, and what the store throws.
bool has_begun(FileReader& reader, BundlePaths::Clock::time_point deadline) {
    try {
        return reader.begin(deadline);
    } catch (const system_error&) {
        // The store failed, whatever the bundle is.
        throw;
    } catch (const runtime_error& error) {
        throw Unusable(error.what());
    }
}

// The range of file request asks for, or none for all of it: of a file whose
// parts' sizes are recorded, for a GET alone (RFC 9110 §14.2), and only when
// any If-Range is the file's entity_tag (HttpApi §19).
optional<ByteRange> range_of(const Bundle::File& file, const optional<string>& entity_tag,
                             const Request& request) {
    const auto asked = field_of(request, range_header);
    const auto if_range = field_of(request, if_range_header);
    const auto size = file.size();

    if (!asked || head_method == request.method() || !file.sizes() || !size) {
        return nullopt;
    }

    if (if_range && if_range != entity_tag) {
        return nullopt;
    }

    auto range = ByteRange::try_parse(*asked, *size);

    if (!range) {
        lDebug << "Sent all of a file, ignoring the range asked for:" << *asked;
    }

    return range;
}

// Has the node look for each of missing, and waits for them. Whether to look
// in store again comes back: when they are all there, or it is time to ask
// for them again, but not past deadline, nor once the node is stopping.
bool await_all(const IDataSource& store, Arrivals& arrivals,
               FileReader::Milliseconds retry_after_ms, const Reader::Missing& missing,
               BundlePaths::Clock::time_point deadline) {
    const auto ask_again = BundlePaths::Clock::now() + max(retry_after_ms, shortest_retry_ms);
    const auto until = min(deadline, ask_again);

    for (const auto& identifier : missing) {
        Channel::post(DataNotFound{identifier});
    }

    const auto has_come = [&store, &arrivals, until](const Identifier& identifier) {
        return arrivals.await(identifier, until, [&store, &identifier] {
            return store.get(identifier).has_value();
        });
    };
    const auto all_came = all_of(missing.begin(), missing.end(), has_come);
    const auto now = BundlePaths::Clock::now();

    // A wait cut short is one the arrivals were stopped in.
    return all_came || (now >= until && now < deadline);
}

// What reads file, or range of it. Throws Unusable for a file it cannot read.
unique_ptr<FileReader> reader_of(const IDataSource::Ptr& store, Arrivals& arrivals,
                                 const FileReader::Settings& parts, const Bundle::File& file,
                                 const optional<ByteRange>& range) {
    optional<FileReader::Span> span;

    if (range) {
        span = FileReader::Span{range->start(), range->start() + range->size()};
    }

    try {
        return make_unique<FileReader>(file, span, store, arrivals, parts);
    } catch (const invalid_argument& error) {
        throw Unusable(error.what());
    }
}

} // namespace

namespace web {

optional<BundlePaths::Place> BundlePaths::place_of(const Entries& entries, string_view path) {
    auto reached = Walk(entries, path).reached();

    if (!reached) {
        return nullopt;
    }

    const auto* const file = file_at(entries, *reached);

    return Place{*std::move(reached), file};
}

void BundlePaths::answer_moved(const string& path, Response& response, string_view before) {
    Url location;

    location.set_path(path);
    response.set_status_code(Status::Found);
    response.headers().set(location_header, string(before) + location.to_string());
}

BundlePaths::BundlePaths(IDataSource::Ptr store, Arrivals& arrivals, Reader::Limits limits,
                         const FileReader::Settings& parts)
    : m_store(std::move(store))
    , m_arrivals(&arrivals)
    , m_parts(checked(parts))
    , m_reader(m_store, limits) {}

BundlePaths::Clock::time_point BundlePaths::deadline_from_now() const {
    return Clock::now() + m_parts.part_wait_ms;
}

Reader::ContentsPtr BundlePaths::contents(const Reader::Name& bundle, Clock::time_point deadline,
                                          Response& response) {
    // So that the bundle is not let go of while it is read.
    Channel::post(DataRequested{Reader::identifier_of(bundle)});

    try {
        auto result = m_reader.read(bundle);

        while (const auto* missing = get_if<Reader::Missing>(&result)) {
            if (!await_all(*m_store, *m_arrivals, m_parts.retry_after_ms, *missing, deadline)) {
                Problem::answer_unavailable("The bundle is not all stored here yet; it is being "
                                            "looked for.",
                                            m_parts.retry_after_ms, response);
                return nullptr;
            }

            // An extension that came may name others.
            result = m_reader.read(bundle);
        }

        return get<Reader::ContentsPtr>(std::move(result));
    } catch (const invalid_argument& error) {
        throw Unusable(error.what());
    }
}

void BundlePaths::answer_file(const Bundle::File& file, const string& path,
                              const Request& request, Clock::time_point deadline,
                              Response& response, ConnectionInfo& connection) const {
    const auto entity_tag = entity_tag_of(file);
    const auto range = range_of(file, entity_tag, request);

    if (range && !range->is_satisfiable()) {
        answer_unsatisfiable(*range, response);
        offer_ranges(file, entity_tag, response);
        return;
    }

    auto reader = reader_of(m_store, *m_arrivals, m_parts, file, range);

    // A HEAD sends no part, so it waits for none.
    if (head_method != request.method() && !has_begun(*reader, deadline)) {
        Problem::answer_unavailable("The file's parts are not all stored here yet; they are "
                                    "being looked for.",
                                    m_parts.retry_after_ms, response);
        return;
    }

    // A file of no parts holds nothing, whether or not that is recorded.
    const auto size = file.parts().empty() ? optional<uint64_t>(0) : reader->size();

    if (!size) {
        throw Unusable("The file's bundle does not record its size, which the node needs to "
                       "send it");
    }

    answer_sent(file, path, range, response);
    offer_ranges(file, entity_tag, response);
    connection.send_body(std::move(reader), static_cast<size_t>(*size));
}

} // namespace web
