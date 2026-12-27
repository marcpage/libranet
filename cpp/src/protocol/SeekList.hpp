#pragma once

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "Body.hpp"
#include "logger/Logger.hpp"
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

inline SeekList SeekList::from_body(std::string_view body, std::size_t decompressed_limit) {
    const auto list = Body::read(body, decompressed_limit, body_kind);

    if (!list.is_object()) {
        throw std::invalid_argument("A seek list must be a JSON object");
    }

    auto data = _entries<storage::Identifier>(list, data_key, &storage::Identifier::from_text);
    auto search = _entries<storage::HashPrefix>(list, search_key, &storage::HashPrefix::parse);

    return SeekList(std::move(data), std::move(search));
}

inline SeekList::SeekList(std::vector<storage::Identifier> data,
                          std::vector<storage::HashPrefix> search)
    : m_data(std::move(data))
    , m_search(std::move(search)) {
}

inline const std::vector<storage::Identifier>& SeekList::data() const noexcept {
    return m_data;
}

inline const std::vector<storage::HashPrefix>& SeekList::search() const noexcept {
    return m_search;
}

inline Body SeekList::body(std::size_t limit) const {
    const auto count_of_each = std::max(m_data.size(), m_search.size());

    return Body::write(body_kind, count_of_each, [this](std::size_t count) {
        return _json(count).dump();
    }, limit);
}

inline bool operator==(const SeekList& left, const SeekList& right) {
    return left.m_data == right.m_data && left.m_search == right.m_search;
}

inline bool operator!=(const SeekList& left, const SeekList& right) {
    return !(left == right);
}

// The entries of list's member key, each read with parse, or none when list
// has no such member. Those parse cannot read are left out, and logged
// together. Throws std::invalid_argument for a member that is not an array.
template<typename Entry, typename Parse>
inline std::vector<Entry> SeekList::_entries(const types::Json& list, std::string_view key,
                                             Parse parse) {
    const auto* const values = list.find(key);
    std::vector<Entry> entries;

    if (nullptr == values) {
        return entries;
    }

    if (!values->is_array()) {
        throw std::invalid_argument("A seek list's \"" + std::string(key)
                                    + "\" must be an array");
    }

    for (const auto& value : values->array()) {
        if (auto entry = _entry<Entry>(value, parse)) {
            entries.push_back(std::move(*entry));
        }
    }

    if (entries.size() < values->size()) {
        lDebug << "Left out" << values->size() - entries.size() << "of the" << values->size()
               << "entries of a seek list's" << key << "that cannot be read";
    }

    return entries;
}

// The entry value names, read with parse, or nothing when value is not text
// that parse can read.
template<typename Entry, typename Parse>
inline std::optional<Entry> SeekList::_entry(const types::Json& value, Parse parse) {
    if (!value.is_string()) {
        return std::nullopt;
    }

    try {
        return parse(value.string());
    } catch (const std::invalid_argument&) {
        return std::nullopt;
    }
}

// The first count of each kind, as HttpApi §10.7.1 lists them.
inline types::Json SeekList::_json(std::size_t count) const {
    return types::Json(types::Json::Object{
        {std::string(data_key), _texts(m_data, count)},
        {std::string(search_key), _texts(m_search, count)},
    });
}

// The text of each of the first count entries.
template<typename Entry>
inline types::Json::Array SeekList::_texts(const std::vector<Entry>& entries,
                                           std::size_t count) {
    const auto kept = std::next(entries.begin(),
                                static_cast<std::ptrdiff_t>(std::min(count, entries.size())));
    types::Json::Array texts;

    std::transform(entries.begin(), kept, std::back_inserter(texts),
                   [](const Entry& entry) { return types::Json(entry.to_string()); });
    return texts;
}

} // namespace protocol
