#include "SearchResults.hpp"

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "Body.hpp"
#include "http/HeaderNames.hpp"
#include "http/MediaTypes.hpp"
#include "http/Response.hpp"
#include "http/ResponseCode.hpp"
#include "logger/Logger.hpp"
#include "storage/Identifier.hpp"
#include "types/Json.hpp"

using http::content_encoding_header;
using http::json_content_type;
using http::Response;
using http::ResponseCode;
using protocol::SearchResults;
using std::back_inserter;
using std::invalid_argument;
using std::next;
using std::ptrdiff_t;
using std::size_t;
using std::string;
using std::string_view;
using std::transform;
using storage::Identifier;
using types::Json;

namespace {

using Identifiers = SearchResults::Identifiers;

// What Body calls one.
constexpr string_view body_kind = "search answer";
constexpr string_view results_member = "results";

// The answer naming the first count of the results, as compact JSON.
string json_text(const Identifiers& results, size_t count) {
    const auto end = next(results.begin(), static_cast<ptrdiff_t>(count));
    Json::Array entries;
    Json::Object members;

    entries.reserve(count);
    transform(results.begin(), end, back_inserter(entries), [](const auto& identifier) {
        return Json(identifier.to_string());
    });
    members.emplace(results_member, std::move(entries));
    return Json(std::move(members)).to_string();
}

// The identifiers an answer names, in its order, less its entries that name
// none. Throws std::invalid_argument for a value that is not an object
// holding a "results" array.
Identifiers identifiers_in(const Json& value) {
    const auto* const results = value.find(results_member);

    if (nullptr == results || !results->is_array()) {
        throw invalid_argument("A search answer must be an object holding a \"results\" "
                               "array");
    }

    const auto& entries = results->array();
    Identifiers identifiers;

    for (const auto& entry : entries) {
        auto identifier = Identifier::try_from_json(entry);

        if (identifier) {
            identifiers.push_back(std::move(*identifier));
        }
    }

    if (identifiers.size() < entries.size()) {
        lDebug << "Leaving out" << entries.size() - identifiers.size()
               << "entries of a search answer that are not identifiers of a supported algorithm";
    }

    return identifiers;
}

} // namespace

namespace protocol {

SearchResults SearchResults::from_body(string_view body,
                                       size_t decompressed_limit) {
    return SearchResults(identifiers_in(Body::read(body, decompressed_limit, body_kind)));
}

SearchResults::SearchResults(Identifiers results)
    : m_results(std::move(results)) {}

const SearchResults::Identifiers& SearchResults::results() const noexcept {
    return m_results;
}

Body SearchResults::body() const {
    return Body::write(body_kind, m_results.size(), [this](size_t count) {
        return json_text(m_results, count);
    });
}

void SearchResults::answer(Response& response) const {
    auto written = body();

    if (written.compressed) {
        response.headers().set(content_encoding_header, "deflate");
    }

    response.answer(ResponseCode::Status::Ok, json_content_type,
                    std::move(written.text));
}

} // namespace protocol
