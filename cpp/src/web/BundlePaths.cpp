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

#include "ConnectionInfo.hpp"
#include "bundle/Bundle.hpp"
#include "bundle/EntryPath.hpp"
#include "bundle/FileReader.hpp"
#include "bundle/Layers.hpp"
#include "bundle/PathWalk.hpp"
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
#include "storage/ShunnedContent.hpp"

using bundle::Bundle;
using bundle::EntryPath;
using bundle::FileReader;
using bundle::Layers;
using bundle::PathWalk;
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
using std::any_of;
using std::get;
using std::get_if;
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
using storage::Arrivals;
using storage::DataNotFound;
using storage::DataRequested;
using storage::IDataSource;
using storage::Identifier;
using storage::ShunnedContent;
using web::BundlePaths;
using web::ConnectionInfo;

namespace {

using Entries = Layers::Entries;
using Status = ResponseCode::Status;
using Unusable = BundlePaths::Unusable;

// The value of request's field name, or none when it has none.
optional<string> field_of(const Request& request, string_view name) {
    const auto value = request.headers().get(name);

    return value ? optional<string>(*value) : nullopt;
}

// MARK: Paths

// The file at path, the root's being empty, or null when there is none.
const Bundle::File* file_at(const Entries& entries, const string& path) {
    const auto entry = path.empty() ? entries.end() : entries.find(EntryPath::parse(path));

    return entry == entries.end() ? nullptr : get_if<Bundle::File>(&entry->second);
}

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
        return reader.await_first_part(deadline);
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

// What reads file, or range of it. Throws Unusable for a file it cannot read.
unique_ptr<FileReader> reader_of(const IDataSource::Ptr& store, Arrivals& arrivals,
                                 const FileReader::Settings& part_settings,
                                 const Bundle::File& file,
                                 const optional<ByteRange>& range) {
    optional<FileReader::Span> span;

    if (range) {
        span = FileReader::Span{range->start(), range->start() + range->size()};
    }

    try {
        return make_unique<FileReader>(file, span, store, arrivals, part_settings);
    } catch (const invalid_argument& error) {
        throw Unusable(error.what());
    }
}

} // namespace

namespace web {

optional<BundlePaths::Place> BundlePaths::place_of(const Entries& entries, string_view path) {
    auto result = PathWalk::follow(entries, path);
    auto* const reached = get_if<string>(&result);

    if (nullptr == reached) {
        return nullopt;
    }

    const auto* const file = file_at(entries, *reached);

    return Place{std::move(*reached), file};
}

void BundlePaths::answer_moved(const string& path, Response& response, string_view before) {
    Url location;

    location.set_path(path);
    response.set_status_code(Status::Found);
    response.headers().set(location_header, string(before) + location.to_string());
}

bool BundlePaths::await_all(const IDataSource& store, Arrivals& arrivals,
                            FileReader::Milliseconds retry_after_ms,
                            const Reader::Missing& missing, Clock::time_point deadline) {
    const auto ask_again = Clock::now() + max(retry_after_ms, FileReader::Settings::min_retry_ms);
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
    const auto now = Clock::now();

    // A wait cut short is one the arrivals were stopped in.
    return all_came || (now >= until && now < deadline);
}

bool BundlePaths::answer_if_shunned(const ShunnedContent::Ptr& shunned,
                                    const Reader::Missing& needed, Response& response) {
    const auto is_shunned = [&shunned](const Identifier& identifier) {
        return shunned->includes(identifier);
    };

    if (!shunned || !any_of(needed.begin(), needed.end(), is_shunned)) {
        return false;
    }

    Problem(Status::NotFound, "The content is not stored here, and was not found lately.")
        .answer(response);
    return true;
}

BundlePaths::BundlePaths(IDataSource::Ptr store, Arrivals& arrivals, Reader::Limits limits,
                         const FileReader::Settings& part_settings)
    : m_store(std::move(store))
    , m_arrivals(&arrivals)
    , m_part_settings(FileReader::checked(part_settings))
    , m_reader(m_store, limits, part_settings.shunned) {}

BundlePaths::Clock::time_point BundlePaths::deadline_from_now() const {
    return Clock::now() + m_part_settings.part_wait_ms;
}

Reader::ContentsPtr BundlePaths::contents(const Reader::Name& bundle, Clock::time_point deadline,
                                          Response& response) {
    if (answer_if_shunned(m_part_settings.shunned, {Reader::identifier_of(bundle)}, response)) {
        return nullptr;
    }

    // So that the bundle is not let go of while it is read.
    Channel::post(DataRequested{Reader::identifier_of(bundle)});

    try {
        auto result = m_reader.read(bundle);

        while (const auto* missing = get_if<Reader::Missing>(&result)) {
            if (answer_if_shunned(m_part_settings.shunned, *missing, response)) {
                return nullptr;
            }

            if (!await_all(*m_store, *m_arrivals, m_part_settings.retry_after_ms, *missing,
                           deadline)) {
                Problem::answer_unavailable("The bundle is not all stored here yet; it is being "
                                            "looked for.",
                                            m_part_settings.retry_after_ms, response);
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

    auto reader = reader_of(m_store, *m_arrivals, m_part_settings, file, range);

    // A HEAD sends no part, so it waits for none.
    if (head_method != request.method() && !has_begun(*reader, deadline)) {
        Problem::answer_unavailable("The file's parts are not all stored here yet; they are "
                                    "being looked for.",
                                    m_part_settings.retry_after_ms, response);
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
