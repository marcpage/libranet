#include "SignedHandler.hpp"

#include <cstddef>
#include <initializer_list>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "bundle/FileReader.hpp"
#include "bundle/SignedBundle.hpp"
#include "http/ApiPaths.hpp"
#include "http/HeaderNames.hpp"
#include "http/HeaderValues.hpp"
#include "http/MediaTypes.hpp"
#include "http/Methods.hpp"
#include "http/Problem.hpp"
#include "http/Request.hpp"
#include "http/Response.hpp"
#include "http/ResponseCode.hpp"
#include "logger/Logger.hpp"
#include "msg/Channel.hpp"
#include "storage/Arrivals.hpp"
#include "storage/DataRequested.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"
#include "types/Check.hpp"
#include "types/Converter.hpp"
#include "types/Json.hpp"
#include "types/SharedSettings.hpp"
#include "web/BundlePaths.hpp"
#include "web/ConnectionInfo.hpp"
#include "web/Refusals.hpp"

using api::SignedHandler;
using bundle::FileReader;
using bundle::SignedBundle;
using http::cache_control_header;
using http::get_method;
using http::immutable_cache_control;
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
using storage::Arrivals;
using storage::DataRequested;
using storage::IDataSource;
using storage::Identifier;
using types::app_wait_setting;
using types::Check;
using types::Converter;
using types::Json;
using types::retry_after_setting;
using web::BundlePaths;
using web::ConnectionInfo;
using web::Refusals;

namespace {

using Milliseconds = FileReader::Milliseconds;
using Status = ResponseCode::Status;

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
        Refusals::answer(
            Problem(Problem::Type::InvalidContentAddress, Status::BadRequest, error.what()),
            request, connection, response);
        return nullopt;
    }
}

// How a request waits for what the store lacks.
struct Wait {
    IDataSource::Ptr store;
    Arrivals* arrivals = nullptr;
    Milliseconds retry_after_ms;
    BundlePaths::Clock::time_point deadline;
};

// What read, which needs what identifier names, gives, once it gives
// something; or nothing when that is not stored by the wait's deadline, having
// answered 503 (HttpApi §5.2).
template<typename Read>
auto read_once_stored(const Identifier& identifier, const Wait& wait, Response& response,
                      const Read& read) {
    auto result = read();

    while (!result
           && BundlePaths::await_all(*wait.store, *wait.arrivals, wait.retry_after_ms, {identifier},
                                     wait.deadline)) {
        result = read();
    }

    if (!result) {
        Problem::answer_unavailable(
            identifier.to_string() + " is not stored here yet; it is being looked for.",
            wait.retry_after_ms, response);
    }

    return result;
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
// signer's key; or 503 when the key does not come, or 400 when it does not
// check.
void answer_checked(const SignedBundle& bundle, const Identifier& identifier, const Wait& wait,
                    Response& response) {
    try {
        const auto contents =
            read_once_stored(bundle.signer(), wait, response,
                             [&bundle, &wait] { return bundle.contents(*wait.store); });

        if (!contents) {
            return;
        }

        const Json answer(Json::Object{
            {"id", identifier.to_string()},
            {"signer", bundle.signer().to_string()},
            {"contents", *contents},
        });

        response.answer(Status::Ok, json_content_type, answer.to_string());
        response.headers().set(cache_control_header, immutable_cache_control);
    } catch (const SignedBundle::Unverified& error) {
        refuse(identifier, Problem::Type::InvalidBundleSignature, error.what(), response);
    }
}

} // namespace

namespace api {

SignedHandler::SignedHandler(IDataSource::Ptr store, Arrivals& arrivals,
                             size_t max_decompressed_content_bytes,
                             const FileReader::Settings& parts)
    : m_store(Check::present(std::move(store), "A SignedHandler's store"))
    , m_arrivals(&arrivals)
    , m_max_decompressed_content_bytes(max_decompressed_content_bytes)
    , m_parts(parts) {
    (void)Check::at_least(m_parts.part_wait_ms, Milliseconds::zero(), app_wait_setting);
    (void)Check::at_least(m_parts.retry_after_ms, Milliseconds::zero(), retry_after_setting);
}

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

    Channel::post(DataRequested{*identifier});

    const Wait wait{
        m_store,
        m_arrivals,
        m_parts.retry_after_ms,
        BundlePaths::Clock::now() + m_parts.part_wait_ms,
    };
    const auto body =
        read_once_stored(*identifier, wait, response,
                         [this, &identifier] { return m_store->get(*identifier); });

    if (!body) {
        return;
    }

    const auto bundle =
        bundle_or_refusal(*body, *identifier, m_max_decompressed_content_bytes, response);

    if (bundle) {
        answer_checked(*bundle, *identifier, wait, response);
    }
}

} // namespace api
