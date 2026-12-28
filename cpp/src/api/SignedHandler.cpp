#include "SignedHandler.hpp"

#include <cstddef>
#include <initializer_list>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "bundle/SignedBundle.hpp"
#include "http/ApiPaths.hpp"
#include "http/HeaderNames.hpp"
#include "http/MediaTypes.hpp"
#include "http/Methods.hpp"
#include "http/Problem.hpp"
#include "http/Request.hpp"
#include "http/Response.hpp"
#include "http/ResponseCode.hpp"
#include "logger/Logger.hpp"
#include "msg/Channel.hpp"
#include "storage/DataNotFound.hpp"
#include "storage/DataRequested.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"
#include "types/Check.hpp"
#include "types/Converter.hpp"
#include "types/Json.hpp"
#include "web/ConnectionInfo.hpp"

using api::SignedHandler;
using bundle::SignedBundle;
using http::cache_control_header;
using http::get_method;
using http::json_content_type;
using http::Problem;
using http::Request;
using http::Response;
using http::ResponseCode;
using http::signed_path_prefix;
using msg::Channel;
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
using types::Check;
using types::Converter;
using types::Json;
using web::ConnectionInfo;

namespace {

using Milliseconds = SignedHandler::Milliseconds;
using Status = ResponseCode::Status;

// The methods /data/signed/{algorithm}/{hash} takes, as Allow names them.
constexpr initializer_list<string_view> allowed_methods{get_method};

// What an identifier names never changes (HttpApi §20).
constexpr string_view cached_for_good = "public, max-age=31536000, immutable";

// The "{algorithm}/{hash}" request names, not yet checked, when its path is
// /data/signed/{algorithm}/{hash}, neither part empty; nothing otherwise.
optional<string_view> signed_path(const Request& request) {
    const auto path = request.path();

    if (path.substr(0, signed_path_prefix.size()) != signed_path_prefix) {
        return nullopt;
    }

    const auto named = path.substr(signed_path_prefix.size());
    const auto slash = named.find('/');

    if (0 == slash || string_view::npos == slash || named.size() - 1 == slash
        || string_view::npos != named.find('/', slash + 1)) {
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
        lDebug << "Refused" << request.method() << request.uri() << "from"
               << connection.remote_address().to_string() + ":" << error.what();
        Problem(Problem::Type::InvalidContentAddress, Status::BadRequest, error.what())
            .answer(response);
        return nullopt;
    }
}

// Has the node's other parts look for what identifier names, and answers 503
// meanwhile (HttpApi §5.2).
void ask_for(const Identifier& identifier, Milliseconds retry_after_ms, Response& response) {
    Channel::post(DataNotFound{identifier});
    Problem::answer_unavailable(
        identifier.to_string() + " is not stored here yet; it is being looked for.",
        retry_after_ms, response);
}

// Answers 400 for the content identifier names, of type, saying why.
void refuse(const Identifier& identifier, Problem::Type type, const string& why,
            Response& response) {
    lDebug << "Refused to check" << identifier.to_string() + ":" << why;
    Problem(type, Status::BadRequest, why).answer(response);
}

// The signed bundle in body, stored under identifier. Throws invalid_argument,
// saying why, when it holds none, or is over limit bytes once decompressed.
SignedBundle bundle_in(const IDataSource::Data& body, const Identifier& identifier,
                       size_t limit) {
    const auto content = identifier.content_of(body, limit);

    if (!content) {
        throw invalid_argument("What is stored does not match its address, or holds over "
                               + to_string(limit) + " bytes");
    }

    const auto text = Converter::text_of(*content);

    // A drop's nonce follows its last null byte (HttpApi §9). With none, it is
    // all content.
    return SignedBundle::parse(string_view(text).substr(0, text.rfind('\0')));
}

// As bundle_in(), or nothing when it throws, having answered 400 saying why.
optional<SignedBundle> bundle_or_refusal(const IDataSource::Data& body,
                                         const Identifier& identifier, size_t limit,
                                         Response& response) {
    try {
        return bundle_in(body, identifier, limit);
    } catch (const invalid_argument& error) {
        refuse(identifier, Problem::Type::UnusableBundle, error.what(), response);
        return nullopt;
    }
}

// What bundle, which identifier names, signs, once it checks under its
// signer's key; or 503 while store lacks the key, or 400 when it does not
// check.
void answer_checked(const SignedBundle& bundle, const IDataSource& store,
                    const Identifier& identifier, Milliseconds retry_after_ms,
                    Response& response) {
    try {
        const auto contents = bundle.contents(store);

        if (!contents) {
            ask_for(bundle.signer(), retry_after_ms, response);
            return;
        }

        const Json answer(Json::Object{
            {"id", identifier.to_string()},
            {"signer", bundle.signer().to_string()},
            {"contents", *contents},
        });

        response.answer(Status::Ok, json_content_type, answer.to_string());
        response.headers().set(cache_control_header, cached_for_good);
    } catch (const SignedBundle::Unverified& error) {
        refuse(identifier, Problem::Type::InvalidBundleSignature, error.what(), response);
    }
}

} // namespace

namespace api {

SignedHandler::SignedHandler(IDataSource::Ptr store, size_t content_bytes,
                             Milliseconds retry_after_ms)
    : m_store(Check::present(std::move(store), "A SignedHandler's store"))
    , m_content_bytes(content_bytes)
    , m_retry_after_ms(Check::at_least(retry_after_ms, Milliseconds::zero(),
                                       "network.retry_after_seconds")) {}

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

    const auto body = m_store->get(*identifier);

    Channel::post(DataRequested{*identifier});

    if (!body) {
        ask_for(*identifier, m_retry_after_ms, response);
        return;
    }

    const auto bundle = bundle_or_refusal(*body, *identifier, m_content_bytes, response);

    if (bundle) {
        answer_checked(*bundle, *m_store, *identifier, m_retry_after_ms, response);
    }
}

} // namespace api
