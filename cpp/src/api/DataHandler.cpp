#include "DataHandler.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <initializer_list>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "SignatureGuard.hpp"
#include "http/ApiPaths.hpp"
#include "http/HeaderNames.hpp"
#include "http/HeaderValues.hpp"
#include "http/MediaTypes.hpp"
#include "http/Methods.hpp"
#include "http/Problem.hpp"
#include "http/Request.hpp"
#include "http/Response.hpp"
#include "http/ResponseCode.hpp"
#include "msg/Channel.hpp"
#include "storage/DataNotFound.hpp"
#include "storage/DataRequested.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"
#include "storage/Received.hpp"
#include "types/Check.hpp"
#include "types/Converter.hpp"
#include "types/SharedSettings.hpp"
#include "web/ConnectionInfo.hpp"
#include "web/Refusals.hpp"

using api::DataHandler;
using api::SignatureGuard;
using http::cache_control_header;
using http::data_path_prefix;
using http::get_method;
using http::immutable_cache_control;
using http::octet_stream_content_type;
using http::Problem;
using http::put_method;
using http::Request;
using http::Response;
using http::ResponseCode;
using msg::Channel;
using std::array;
using std::find;
using std::initializer_list;
using std::invalid_argument;
using std::nullopt;
using std::optional;
using std::size_t;
using std::string;
using std::string_view;
using std::to_string;
using storage::DataNotFound;
using storage::DataRequested;
using storage::IDataSource;
using storage::Identifier;
using storage::Received;
using storage::store_received;
using types::Check;
using types::Converter;
using types::max_object_bytes_setting;
using types::retry_after_setting;
using web::ConnectionInfo;
using web::Refusals;
using namespace std::string_view_literals;

namespace {

using IsHeldOff = DataHandler::IsHeldOff;
using Milliseconds = DataHandler::Milliseconds;
using Status = ResponseCode::Status;

// The algorithm and hash a path names, not yet checked.
struct DataPath {
    string algorithm;
    string hash;
    bool has_bundle_path = false; // Past the hash, into a bundle
};

// The methods /data/{algorithm}/{hash} takes, as Allow names them.
constexpr initializer_list<string_view> allowed_methods{get_method, put_method};

// The names of the endpoints beneath /data, which are never hash algorithms
// (HttpApi §5), as the Python node lists them.
constexpr array endpoint_names{
    "search"sv,
    "nodes"sv,
    "seek"sv,
    "client"sv,
    "directory"sv,
    "imports"sv,
    "bundles"sv,
    "store"sv,
    "applications"sv,
    "signed"sv,
    "drop"sv,
    "encrypted"sv,
    "users"sv,
    "fallback"sv,
    "session"sv,
    "peers"sv,
    "trust"sv,
    "archives"sv,
    "karma"sv,
    "chaos"sv,
    "zip"sv,
};

// What request names, when its path is /data/{algorithm}/{hash}, or goes on
// past it, neither part empty, and the algorithm is not another endpoint's
// name; nothing otherwise.
optional<DataPath> data_path(const Request& request) {
    const auto rest = request.path_after(data_path_prefix);

    if (!rest) {
        return nullopt;
    }
    const auto slash = rest->find('/');

    if (0 == slash || string_view::npos == slash) {
        return nullopt;
    }

    const auto algorithm = rest->substr(0, slash);
    const auto hash_end = rest->find('/', slash + 1);
    const auto hash = rest->substr(0, hash_end).substr(slash + 1);

    if (hash.empty()
        || find(endpoint_names.begin(), endpoint_names.end(), algorithm)
               != endpoint_names.end()) {
        return nullopt;
    }

    return DataPath{string(algorithm), string(hash), string_view::npos != hash_end};
}

// The identifier path, of request on connection, names, or nothing when it
// names none that is valid, having answered 400 saying why (HttpApi §5.4).
optional<Identifier> identifier_of(DataPath path, const Request& request, Response& response,
                                   const ConnectionInfo& connection) {
    try {
        return Identifier(std::move(path.algorithm), std::move(path.hash));
    } catch (const invalid_argument& error) {
        Refusals::answer_invalid(Problem::Type::InvalidContentAddress, error, request, connection,
                                 response);
        return nullopt;
    }
}

// Answers 413 for a body of size bytes, larger than the limit a PUT may
// have.
void answer_too_large(size_t size, size_t limit, Response& response) {
    Problem(Problem::Type::ContentTooLarge, Status::PayloadTooLarge,
            "Request bodies are limited to " + to_string(limit) + " bytes; this one has "
                + to_string(size) + ".")
        .answer(response);
}

// Answers 400 for a body that is not the content identifier names, as it
// is, nor once decompressed to no more than limit bytes.
void answer_not_content(const Identifier& identifier, size_t limit, Response& response) {
    Problem(Status::BadRequest, "The body is not the content " + identifier.to_string()
                                    + ", as it is, nor once decompressed to at most "
                                    + to_string(limit) + " bytes.")
        .answer(response);
}

// Answers 503 for a PUT of content being handed off. To say it is held could
// have the peer sending it delete its copy, as this node is about to.
void answer_departing(Milliseconds retry_after_ms, Response& response) {
    Problem::answer_unavailable("The content is being handed off to another node.",
                                retry_after_ms, response);
}

// The body stored, as it was put; or 503, telling the node's other parts
// that the content was needed, so that they look for it; or 404, while a
// search for it is held off. Either way, tells them it was asked for.
void answer_get(const IDataSource& store, const IsHeldOff& is_held_off,
                Milliseconds retry_after_ms, const Identifier& identifier, Response& response) {
    const auto body = store.get(identifier);

    Channel::post(DataRequested{identifier});

    if (!body && is_held_off && is_held_off(identifier)) {
        Problem(Status::NotFound, "The content is not stored here, and was not found lately.")
            .answer(response);
        return;
    }

    if (!body) {
        Channel::post(DataNotFound{identifier});
        Problem::answer_unavailable("The content is not stored here yet; it is being looked for.",
                                    retry_after_ms, response);
        return;
    }

    response.answer(Status::Ok, octet_stream_content_type, Converter::text_of(*body));
    response.headers().set(cache_control_header, immutable_cache_control);
}

// Stores the body as it came, once it is checked to be signed, no larger than
// max_body_bytes, and to be the content, and tells the node's other parts where
// it came from; or says why not.
void answer_put(const IDataSource& store, size_t max_decompressed_content_bytes,
                size_t max_body_bytes, const Identifier& identifier, const Request& request,
                Response& response, const ConnectionInfo& connection) {
    if (!SignatureGuard::accept_or_answer(request, response)) {
        return;
    }

    if (request.body().size() > max_body_bytes) {
        answer_too_large(request.body().size(), max_body_bytes, response);
        return;
    }

    const auto body = Converter::bytes_of(request.body());

    const auto received =
        store_received(store, identifier, body, max_decompressed_content_bytes, connection.node());

    if (Received::WrongContent == received) {
        answer_not_content(identifier, max_decompressed_content_bytes, response);
        return;
    }

    response.set_status_code(Received::Stored == received ? Status::Created : Status::Ok);
}

} // namespace

namespace api {

DataHandler::DataHandler(IDataSource::Ptr store, size_t max_decompressed_content_bytes,
                         Milliseconds retry_after_ms, IsHeldOff is_held_off, size_t max_body_bytes,
                         Handler read_into, IsDeparting is_departing)
    : m_store(std::move(store))
    , m_max_decompressed_content_bytes(max_decompressed_content_bytes)
    , m_retry_after_ms(Check::at_least(retry_after_ms, Milliseconds::zero(), retry_after_setting))
    , m_is_held_off(std::move(is_held_off))
    , m_max_body_bytes(Check::within(max_body_bytes, size_t{1}, protocol_max_body_bytes,
                                     max_object_bytes_setting))
    , m_read_into(std::move(read_into))
    , m_is_departing(std::move(is_departing)) {}

void DataHandler::operator()(const Request& request, Response& response,
                             ConnectionInfo& connection) const {
    auto path = data_path(request);

    if (!path || (path->has_bundle_path && !m_read_into)) {
        Problem::answer_not_found(response);
        return;
    }

    if (path->has_bundle_path) {
        m_read_into(request, response, connection);
        return;
    }

    const auto method = request.method();

    if (get_method != method && put_method != method) {
        Problem::answer_method_not_allowed(request, allowed_methods, response);
        return;
    }

    const auto identifier = identifier_of(std::move(*path), request, response, connection);

    if (!identifier) {
        return;
    }

    if (get_method == method) {
        answer_get(*m_store, m_is_held_off, m_retry_after_ms, *identifier, response);
    } else if (m_is_departing && m_is_departing(*identifier)) {
        // Asked before the store is, so that of two nodes handing the same
        // content to each other, one at least refuses it.
        answer_departing(m_retry_after_ms, response);
    } else {
        answer_put(*m_store, m_max_decompressed_content_bytes, m_max_body_bytes, *identifier,
                   request, response, connection);
    }
}

} // namespace api
