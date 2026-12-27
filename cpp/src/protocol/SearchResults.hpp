#pragma once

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
#include "types/Constants.hpp"
#include "types/Json.hpp"

namespace protocol {

// A search's answer (HttpApi §6.1, §10.7.2), best match first.
class SearchResults {
public:
    using Identifiers = std::vector<storage::Identifier>;

    // JSON, or zlib-compressed JSON of no more than decompressed_limit bytes.
    // An entry of an unsupported algorithm is left out. Throws
    // std::invalid_argument for a body that is neither, or not an object
    // holding a "results" array.
    [[nodiscard]] static SearchResults from_body(
        std::string_view body, std::size_t decompressed_limit = types::max_decompressed_list_size);

    explicit SearchResults(Identifiers results);

    [[nodiscard]] const Identifiers& results() const noexcept;
    // Naming as many of the results, from the first, as fit in Body::max_size.
    [[nodiscard]] Body body() const;
    // With 200, and a Content-Encoding when the body is compressed.
    void answer(http::Response& response) const;

private:
    // What Body calls one.
    static constexpr std::string_view body_kind = "search answer";
    static constexpr std::string_view results_member = "results";

    Identifiers m_results;

    [[nodiscard]] std::string _json_text(std::size_t count) const;
    [[nodiscard]] static Identifiers _identifiers(const types::Json& value);
};

inline SearchResults SearchResults::from_body(std::string_view body,
                                              std::size_t decompressed_limit) {
    return SearchResults(_identifiers(Body::read(body, decompressed_limit, body_kind)));
}

inline SearchResults::SearchResults(Identifiers results)
    : m_results(std::move(results)) {}

inline const SearchResults::Identifiers& SearchResults::results() const noexcept {
    return m_results;
}

inline Body SearchResults::body() const {
    return Body::write(body_kind, m_results.size(), [this](std::size_t count) {
        return _json_text(count);
    });
}

inline void SearchResults::answer(http::Response& response) const {
    auto written = body();

    if (written.compressed) {
        response.headers().set(http::content_encoding_header, "deflate");
    }

    response.answer(http::ResponseCode::Status::Ok, http::json_content_type,
                    std::move(written.text));
}

// The answer naming the first count of the results, as compact JSON.
inline std::string SearchResults::_json_text(std::size_t count) const {
    const auto end = std::next(m_results.begin(), static_cast<std::ptrdiff_t>(count));
    types::Json::Array entries;
    types::Json::Object members;

    entries.reserve(count);
    std::transform(m_results.begin(), end, std::back_inserter(entries), [](const auto& identifier) {
        return types::Json(identifier.to_string());
    });
    members.emplace(results_member, std::move(entries));
    return types::Json(std::move(members)).dump();
}

// The identifiers an answer names, in its order, less its entries that name
// none. Throws std::invalid_argument for a value that is not an object
// holding a "results" array.
inline SearchResults::Identifiers SearchResults::_identifiers(const types::Json& value) {
    const auto* const results = value.find(results_member);

    if (nullptr == results || !results->is_array()) {
        throw std::invalid_argument("A search answer must be an object holding a \"results\" "
                                    "array");
    }

    const auto& entries = results->array();
    Identifiers identifiers;

    for (const auto& entry : entries) {
        auto identifier = storage::Identifier::from_json(entry);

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

} // namespace protocol
