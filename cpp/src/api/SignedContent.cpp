#include "SignedContent.hpp"

#include <cstddef>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "bundle/FileReader.hpp"
#include "bundle/Reader.hpp"
#include "bundle/SignedBundle.hpp"
#include "http/HeaderNames.hpp"
#include "http/HeaderValues.hpp"
#include "http/MediaTypes.hpp"
#include "http/Problem.hpp"
#include "http/Response.hpp"
#include "http/ResponseCode.hpp"
#include "logger/Logger.hpp"
#include "msg/Channel.hpp"
#include "storage/Arrivals.hpp"
#include "storage/DataRequested.hpp"
#include "storage/IDataSource.hpp"
#include "storage/Identifier.hpp"
#include "storage/ShunnedContent.hpp"
#include "types/Check.hpp"
#include "types/Converter.hpp"
#include "types/Json.hpp"
#include "types/SharedSettings.hpp"
#include "web/BundlePaths.hpp"

using api::SignedContent;
using bundle::FileReader;
using bundle::Reader;
using bundle::SignedBundle;
using http::cache_control_header;
using http::immutable_cache_control;
using http::json_content_type;
using http::Problem;
using http::Response;
using http::ResponseCode;
using msg::Channel;
using std::invalid_argument;
using std::nullopt;
using std::optional;
using std::size_t;
using std::string;
using std::string_view;
using storage::Arrivals;
using storage::DataRequested;
using storage::IDataSource;
using storage::Identifier;
using storage::ShunnedContent;
using types::app_wait_setting;
using types::Check;
using types::Converter;
using types::Json;
using types::retry_after_setting;
using web::BundlePaths;

namespace {

using Milliseconds = FileReader::Milliseconds;
using Status = ResponseCode::Status;

// How a request waits for what the store lacks.
struct Wait {
    IDataSource::Ptr store;
    Arrivals* arrivals = nullptr;
    Milliseconds retry_after_ms;
    SignedContent::Clock::time_point deadline;
    ShunnedContent::Ptr shunned;
};

// What read, which needs what identifier names, gives, once it gives
// something; or nothing when that is not stored by the wait's deadline, having
// answered 503 (HttpApi §5.2), or is shunned, having answered 404 (§5.5).
template<typename Read>
auto read_once_stored(const Identifier& identifier, const Wait& wait, Response& response,
                      const Read& read) {
    decltype(read()) result;

    if (BundlePaths::answer_if_shunned(wait.shunned, {identifier}, response)) {
        return result;
    }

    result = read();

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

// The signed bundle text is, read for identifier; or nothing when it is none,
// having answered 400 saying why.
optional<SignedBundle> bundle_or_refusal(string_view text, const Identifier& identifier,
                                         Response& response) {
    try {
        return SignedBundle::parse(text);
    } catch (const invalid_argument& error) {
        refuse(identifier, Problem::Type::UnusableBundle, error.what(), response);
        return nullopt;
    }
}

} // namespace

namespace api {

SignedContent::SignedContent(IDataSource::Ptr store, Arrivals& arrivals,
                             size_t max_decompressed_content_bytes,
                             FileReader::Settings part_settings)
    : m_store(Check::present(std::move(store), "A SignedContent's store"))
    , m_arrivals(&arrivals)
    , m_max_decompressed_content_bytes(max_decompressed_content_bytes)
    , m_part_settings(std::move(part_settings)) {
    (void)Check::at_least(m_part_settings.part_wait_ms, Milliseconds::zero(), app_wait_setting);
    (void)Check::at_least(m_part_settings.retry_after_ms, Milliseconds::zero(),
                          retry_after_setting);
}

SignedContent::Clock::time_point SignedContent::deadline_from_now() const {
    return Clock::now() + m_part_settings.part_wait_ms;
}

optional<string> SignedContent::read(const Identifier& identifier, Clock::time_point deadline,
                                     Response& response) const {
    Channel::post(DataRequested{identifier});

    const Wait wait{
        m_store,
        m_arrivals,
        m_part_settings.retry_after_ms,
        deadline,
        m_part_settings.shunned,
    };
    const auto body = read_once_stored(identifier, wait, response, [this, &identifier] {
        return m_store->get(identifier);
    });

    if (!body) {
        return nullopt;
    }

    try {
        const auto text = Converter::text_of(
            Reader::content_of(identifier, *body, m_max_decompressed_content_bytes));

        // A drop's nonce follows its last null byte (HttpApi §9). With none,
        // it is all content.
        return text.substr(0, text.rfind('\0'));
    } catch (const invalid_argument& error) {
        refuse(identifier, Problem::Type::UnusableBundle, error.what(), response);
        return nullopt;
    }
}

void SignedContent::answer(const Identifier& identifier, string_view text,
                           Clock::time_point deadline, Response& response) const {
    const auto bundle = bundle_or_refusal(text, identifier, response);

    if (!bundle) {
        return;
    }

    try {
        const Wait wait{
            m_store,
            m_arrivals,
            m_part_settings.retry_after_ms,
            deadline,
            m_part_settings.shunned,
        };
        const auto contents =
            read_once_stored(bundle->signer(), wait, response,
                             [this, &bundle] { return bundle->contents(*m_store); });

        if (!contents) {
            return;
        }

        const Json body(Json::Object{
            {"id", identifier.to_string()},
            {"signer", bundle->signer().to_string()},
            {"contents", *contents},
        });

        response.answer(Status::Ok, json_content_type, body.to_string());
        response.headers().set(cache_control_header, immutable_cache_control);
    } catch (const SignedBundle::Unverified& error) {
        refuse(identifier, Problem::Type::InvalidBundleSignature, error.what(), response);
    }
}

} // namespace api
