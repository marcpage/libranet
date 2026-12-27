#pragma once

#include <cstddef>
#include <optional>
#include <string_view>
#include <vector>

#include "Body.hpp"
#include "storage/HashPrefix.hpp"
#include "storage/Identifier.hpp"
#include "types/Constants.hpp"
#include "types/Json.hpp"

namespace protocol {

// What a node seeks and does not hold (HttpApi §10.7.1): content, as "data",
// and hash prefixes, as "search".
class SeekList {
public:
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
    // What Body calls one.
    static constexpr std::string_view body_kind = "seek list";
    static constexpr std::string_view data_key = "data";
    static constexpr std::string_view search_key = "search";

    std::vector<storage::Identifier> m_data;
    std::vector<storage::HashPrefix> m_search;

    template<typename Entry, typename Parse>
    [[nodiscard]] static std::vector<Entry> _entries(const types::Json& list,
                                                     std::string_view key, Parse parse);
    template<typename Entry, typename Parse>
    [[nodiscard]] static std::optional<Entry> _entry(const types::Json& value, Parse parse);
    [[nodiscard]] types::Json _json(std::size_t count) const;
    template<typename Entry>
    [[nodiscard]] static types::Json::Array _texts(const std::vector<Entry>& entries,
                                                   std::size_t count);
};

} // namespace protocol
