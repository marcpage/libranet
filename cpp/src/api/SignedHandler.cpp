#include "SignedHandler.hpp"

#include <cstddef>
#include <initializer_list>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <utility>

#include "bundle/FileReader.hpp"
#include "http/ApiPaths.hpp"
#include "http/Methods.hpp"
#include "http/Problem.hpp"
#include "http/Request.hpp"
#include "http/Response.hpp"
#include "storage/Arrivals.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"
#include "web/ConnectionInfo.hpp"
#include "web/Refusals.hpp"

using api::SignedHandler;
using bundle::FileReader;
using http::get_method;
using http::Problem;
using http::Request;
using http::Response;
using http::signed_path_prefix;
using std::initializer_list;
using std::invalid_argument;
using std::nullopt;
using std::optional;
using std::size_t;
using std::string_view;
using storage::Arrivals;
using storage::IDataSource;
using storage::Identifier;
using web::ConnectionInfo;
using web::Refusals;

namespace {

// The methods /data/signed/{algorithm}/{hash} takes, as Allow names them.
constexpr initializer_list<string_view> allowed_methods{get_method};

// The "{algorithm}/{hash}" request names, not yet checked, when its path is
// /data/signed/{algorithm}/{hash}, neither part empty; nothing otherwise.
optional<string_view> signed_path(const Request& request) {
    const auto named = request.path_after(signed_path_prefix);

    if (!named) {
        return nullopt;
    }
    const auto slash = named->find('/');

    if (0 == slash || string_view::npos == slash || named->size() - 1 == slash
        || string_view::npos != named->find('/', slash + 1)) {
        return nullopt;
    }

    return named;
}

// The identifier text, from the path of request on connection, names, or
// nothing when it names none that is valid, having answered 400 saying why
// (HttpApi §5.4).
optional<Identifier> identifier_of(string_view text, const Request& request, Response& response,
                                   const ConnectionInfo& connection) {
    try {
        return Identifier::parse(text);
    } catch (const invalid_argument& error) {
        Refusals::answer_invalid(Problem::Type::InvalidContentAddress, error, request, connection,
                                 response);
        return nullopt;
    }
}

} // namespace

namespace api {

SignedHandler::SignedHandler(IDataSource::Ptr store, Arrivals& arrivals,
                             size_t max_decompressed_content_bytes,
                             const FileReader::Settings& part_settings)
    : m_content(std::move(store), arrivals, max_decompressed_content_bytes, part_settings) {}

void SignedHandler::operator()(const Request& request, Response& response,
                               const ConnectionInfo& connection) const {
    const auto path = signed_path(request);

    if (!path) {
        Problem::answer_not_found(response);
        return;
    }

    if (get_method != request.method()) {
        Problem::answer_method_not_allowed(request, allowed_methods, response);
        return;
    }

    const auto identifier = identifier_of(*path, request, response, connection);

    if (!identifier) {
        return;
    }

    const auto deadline = m_content.deadline_from_now();
    const auto text = m_content.read(*identifier, deadline, response);

    if (text) {
        m_content.answer(*identifier, *text, deadline, response);
    }
}

} // namespace api
