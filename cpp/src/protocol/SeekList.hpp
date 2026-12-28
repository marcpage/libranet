#pragma once

#include <cstddef>
#include <string_view>
#include <vector>

#include "Body.hpp"
#include "storage/HashPrefix.hpp"
#include "storage/Identifier.hpp"
#include "types/Constants.hpp"

namespace protocol {

// What a node seeks and does not hold (HttpApi §10.7.1): content, as "data",
// and hash prefixes, as "search".
class SeekList {
public:
    // What it is called in what is thrown and logged.
    static constexpr auto kind = "seek list";

    // JSON, or zlib-compressed JSON of no more than decompressed_limit bytes.
    // An entry that is not valid is left out. Throws std::invalid_argument for
    // a body that is neither, or not a seek list.
    [[nodiscard]] static SeekList from_body(
        std::string_view body, std::size_t decompressed_limit = types::max_decompressed_list_size);

    SeekList(std::vector<storage::Identifier> data, std::vector<storage::HashPrefix> search);

    [[nodiscard]] const std::vector<storage::Identifier>& data() const noexcept;
    [[nodiscard]] const std::vector<storage::HashPrefix>& search() const noexcept;

    // Fewer than limit bytes: compressed only when too large, and leaving out
    // from the end of each kind what does not fit even then. Throws
    // std::invalid_argument for a limit too small for an empty list.
    [[nodiscard]] Body body(std::size_t limit = Body::max_size) const;

    // By what each seeks, in order.
    friend bool operator==(const SeekList& left, const SeekList& right);
    friend bool operator!=(const SeekList& left, const SeekList& right);

    SeekList() = default;

private:
    std::vector<storage::Identifier> m_data;
    std::vector<storage::HashPrefix> m_search;
};

} // namespace protocol
