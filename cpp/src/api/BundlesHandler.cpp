#include "BundlesHandler.hpp"

#include <cstddef>
#include <stdexcept>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "app/OwnPages.hpp"
#include "bundle/Bundle.hpp"
#include "bundle/PartWriter.hpp"
#include "http/ApiPaths.hpp"
#include "http/HeaderNames.hpp"
#include "http/MediaTypes.hpp"
#include "http/Methods.hpp"
#include "http/Problem.hpp"
#include "http/Request.hpp"
#include "http/Response.hpp"
#include "http/ResponseCode.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"
#include "types/Converter.hpp"
#include "types/Json.hpp"
#include "web/ConnectionInfo.hpp"
#include "web/Refusals.hpp"

using api::BundlesHandler;
using app::OwnPages;
using bundle::Bundle;
using bundle::PartWriter;
using http::bundles_path;
using http::data_path_prefix;
using http::json_content_type;
using http::location_header;
using http::post_method;
using http::Problem;
using http::Request;
using http::Response;
using http::ResponseCode;
using std::holds_alternative;
using std::invalid_argument;
using std::size_t;
using std::string;
using std::to_string;
using std::vector;
using storage::IDataSource;
using storage::Identifier;
using types::Converter;
using types::Json;
using web::ConnectionInfo;
using web::Refusals;

namespace {

using Status = ResponseCode::Status;

// Of a request, and of its answer.
constexpr auto bundle_member = "bundle";

// The JSON of the bundle request gives whole. Throws invalid_argument when it
// gives none.
Json given_bundle(const Request& request) {
    const auto asked = Json::parse_utf8(request.body(), "A request to make a bundle");
    const auto* const given = asked.find(bundle_member);

    if (nullptr == given) {
        throw invalid_argument("Making a bundle is not offered yet, but for storing one given "
                               "whole as \"bundle\"");
    }

    if (1 != asked.size()) {
        throw invalid_argument("\"bundle\" must be given alone");
    }

    if (!given->is_object()) {
        throw invalid_argument("\"bundle\" must be an object");
    }

    return *given;
}

// What is stored for the bundle that given describes, as the node writes any.
// Throws invalid_argument for one that is not well formed, or that the node
// cannot write.
PartWriter::Data bytes_of(const Json& given) {
    const auto bundle = Bundle::from_json(given);

    if (holds_alternative<Bundle::Signed>(bundle.contents())) {
        throw invalid_argument("A signed bundle cannot be stored this way");
    }

    return Converter::bytes_of(bundle.to_json().to_ascii_string());
}

// Answers with the bundle stored as identifier, and where it is read into
// (HttpApi §12.1).
void answer_made(const Identifier& identifier, Response& response) {
    const auto name = identifier.to_string();

    response.answer(Status::Created, json_content_type,
                    Json(Json::Object{{bundle_member, name}}).to_string());
    response.headers().set(location_header, string(data_path_prefix) + name + "/");
}

// Stores the bundle that given describes with writer, and answers with it, or
// says why not. Throws what the store throws.
void store_whole(const PartWriter& writer, const Json& given, const Request& request,
                 Response& response, const ConnectionInfo& connection) {
    PartWriter::Data data;

    try {
        data = bytes_of(given);
    } catch (const invalid_argument& error) {
        Refusals::answer_invalid(Problem::Type::UnusableBundle, error, request, connection,
                                 response);
        return;
    }

    if (const auto identifier = writer.try_store(data)) {
        answer_made(*identifier, response);
        return;
    }

    Refusals::answer(Problem(Status::BadRequest,
                             "The bundle cannot be stored: its " + to_string(data.size())
                                 + " bytes do not fit in an object of "
                                 + to_string(writer.max_object_bytes()) + ", even compressed."),
                     request, connection, response);
}

} // namespace

namespace api {

BundlesHandler::BundlesHandler(IDataSource::Ptr store, size_t max_object_bytes, OwnPages pages,
                               vector<string> hosts)
    : m_writer(std::move(store), max_object_bytes)
    , m_checks(pages, std::move(hosts), "Making a bundle") {}

void BundlesHandler::operator()(const Request& request, Response& response,
                                const ConnectionInfo& connection) const {
    if (!Problem::accept_or_answer(bundles_path, request, post_method, response)) {
        return;
    }

    if (const auto refused = m_checks.trusted_refusal(request, connection)) {
        refused->answer(response);
        return;
    }

    Json given;

    try {
        given = given_bundle(request);
    } catch (const invalid_argument& error) {
        Refusals::answer_invalid(Problem::Type::InvalidRequest, error, request, connection,
                                 response);
        return;
    }

    store_whole(m_writer, given, request, response, connection);
}

} // namespace api
