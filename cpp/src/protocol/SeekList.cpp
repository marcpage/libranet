#include "SeekList.hpp"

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
#include "types/Json.hpp"

using std::back_inserter;
using std::invalid_argument;
using std::max;
using std::min;
using std::next;
using std::nullopt;
using std::optional;
using std::ptrdiff_t;
using std::size_t;
using std::string;
using std::string_view;
using std::transform;
using std::vector;
using storage::HashPrefix;
using storage::Identifier;
using types::Json;

namespace protocol {

SeekList SeekList::from_body(string_view body, size_t decompressed_limit) {
    const auto list = Body::read(body, decompressed_limit, body_kind);

    if (!list.is_object()) {
        throw invalid_argument("A seek list must be a JSON object");
    }

    auto data = _entries<Identifier>(list, data_key, &Identifier::from_text);
    auto search = _entries<HashPrefix>(list, search_key, &HashPrefix::parse);

    return SeekList(std::move(data), std::move(search));
}

SeekList::SeekList(vector<Identifier> data,
                   vector<HashPrefix> search)
    : m_data(std::move(data))
    , m_search(std::move(search)) {
}

const vector<Identifier>& SeekList::data() const noexcept {
    return m_data;
}

const vector<HashPrefix>& SeekList::search() const noexcept {
    return m_search;
}

Body SeekList::body(size_t limit) const {
    const auto count_of_each = max(m_data.size(), m_search.size());

    return Body::write(body_kind, count_of_each, [this](size_t count) {
        return _json(count).dump();
    }, limit);
}

bool operator==(const SeekList& left, const SeekList& right) {
    return left.m_data == right.m_data && left.m_search == right.m_search;
}

bool operator!=(const SeekList& left, const SeekList& right) {
    return !(left == right);
}

// The entries of list's member key, each read with parse, or none when list
// has no such member. Those parse cannot read are left out, and logged
// together. Throws std::invalid_argument for a member that is not an array.
template<typename Entry, typename Parse>
vector<Entry> SeekList::_entries(const Json& list, string_view key,
                                 Parse parse) {
    const auto* const values = list.find(key);
    vector<Entry> entries;

    if (nullptr == values) {
        return entries;
    }

    if (!values->is_array()) {
        throw invalid_argument("A seek list's \"" + string(key)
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
optional<Entry> SeekList::_entry(const Json& value, Parse parse) {
    if (!value.is_string()) {
        return nullopt;
    }

    try {
        return parse(value.string());
    } catch (const invalid_argument&) {
        return nullopt;
    }
}

// The first count of each kind, as HttpApi §10.7.1 lists them.
Json SeekList::_json(size_t count) const {
    return Json(Json::Object{
        {string(data_key), _texts(m_data, count)},
        {string(search_key), _texts(m_search, count)},
    });
}

// The text of each of the first count entries.
template<typename Entry>
Json::Array SeekList::_texts(const vector<Entry>& entries,
                             size_t count) {
    const auto kept = next(entries.begin(),
                           static_cast<ptrdiff_t>(min(count, entries.size())));
    Json::Array texts;

    transform(entries.begin(), kept, back_inserter(texts),
              [](const Entry& entry) { return Json(entry.to_string()); });
    return texts;
}

} // namespace protocol
