#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include "Body.hpp"
#include "http/Response.hpp"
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

} // namespace protocol
