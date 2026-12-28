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

namespace {

// What Body calls one.
constexpr string_view body_kind = "seek list";
constexpr string_view data_key = "data";
constexpr string_view search_key = "search";

// The entry value names, read with parse, or nothing when value is not text
// that parse can read.
template<typename Entry, typename Parse>
optional<Entry> entry_of(const Json& value, Parse parse) {
    if (!value.is_string()) {
        return nullopt;
    }

    try {
        return parse(value.string());
    } catch (const invalid_argument&) {
        return nullopt;
    }
}

// The entries of list's member key, each read with parse, or none when list
// has no such member. Those parse cannot read are left out, and logged
// together. Throws std::invalid_argument for a member that is not an array.
template<typename Entry, typename Parse>
vector<Entry> entries_in(const Json& list, string_view key, Parse parse) {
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
        if (auto entry = entry_of<Entry>(value, parse)) {
            entries.push_back(std::move(*entry));
        }
    }

    if (entries.size() < values->size()) {
        lDebug << "Left out" << values->size() - entries.size() << "of the" << values->size()
               << "entries of a seek list's" << key << "that cannot be read";
    }

    return entries;
}

// The text of each of the first count entries.
template<typename Entry>
Json::Array texts_of(const vector<Entry>& entries, size_t count) {
    const auto kept = next(entries.begin(),
                           static_cast<ptrdiff_t>(min(count, entries.size())));
    Json::Array texts;

    transform(entries.begin(), kept, back_inserter(texts),
              [](const Entry& entry) { return Json(entry.to_string()); });
    return texts;
}

// The first count of each of data and search, as HttpApi §10.7.1 lists them.
Json json_of(const vector<Identifier>& data, const vector<HashPrefix>& search, size_t count) {
    return Json(Json::Object{
        {string(data_key), texts_of(data, count)},
        {string(search_key), texts_of(search, count)},
    });
}

} // namespace

namespace protocol {

SeekList SeekList::from_body(string_view body, size_t decompressed_limit) {
    const auto list = Body::read(body, decompressed_limit, body_kind);

    if (!list.is_object()) {
        throw invalid_argument("A seek list must be a JSON object");
    }

    auto data = entries_in<Identifier>(list, data_key, &Identifier::try_parse);
    auto search = entries_in<HashPrefix>(list, search_key, &HashPrefix::parse);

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
        return json_of(m_data, m_search, count).to_string();
    }, limit);
}

bool operator==(const SeekList& left, const SeekList& right) {
    return left.m_data == right.m_data && left.m_search == right.m_search;
}

bool operator!=(const SeekList& left, const SeekList& right) {
    return !(left == right);
}

} // namespace protocol
