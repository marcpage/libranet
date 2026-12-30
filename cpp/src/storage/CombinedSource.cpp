#include "CombinedSource.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <numeric>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "DataDir.hpp"
#include "HashPrefix.hpp"
#include "IDataSource.hpp"
#include "Identifier.hpp"

using std::accumulate;
using std::any_of;
using std::invalid_argument;
using std::make_shared;
using std::map;
using std::nullopt;
using std::optional;
using std::set;
using std::size_t;
using std::string;
using std::uintmax_t;
using std::vector;
using std::filesystem::directory_iterator;
using std::filesystem::exists;
using std::filesystem::path;

namespace storage {

CombinedSource::Ptr CombinedSource::create() {
    return make_shared<CombinedSource>();
}

void CombinedSource::add(path directory) {
    add(DataDir::create(std::move(directory)));
}

void CombinedSource::add(IDataSource::Ptr source) {
    m_sources.push_back(std::move(source));
}

void CombinedSource::add_subdirectories(const path& directory) {
    if (!exists(directory)) {
        return;
    }

    for (const auto& entry : directory_iterator(directory)) {
        if (entry.is_directory()) {
            add(entry.path());
        }
    }
}

bool CombinedSource::has(const Identifier& identifier) const {
    return any_of(m_sources.begin(), m_sources.end(),
                  [&identifier](const auto& store) {
        return store->has(identifier);
    });
}

optional<IDataSource::Data> CombinedSource::get(const Identifier& identifier) const {
    for (const auto& store : m_sources) {
        auto value = store->get(identifier);

        if (value.has_value()) {
            return value;
        }
    }

    return nullopt;
}

void CombinedSource::put(const Identifier& identifier, const Data& body) const {
    if (m_sources.empty()) {
        throw invalid_argument("Trying to add data before first store added");
    }

    m_sources.front()->put(identifier, body);
}

bool CombinedSource::remove(const Identifier& identifier) const {
    auto removed = false;

    for (const auto& store : m_sources) {
        removed = store->remove(identifier) || removed;
    }

    return removed;
}

uintmax_t CombinedSource::size() const {
    return accumulate(m_sources.begin(), m_sources.end(), uintmax_t{0},
                      [](uintmax_t total, const auto& store) {
        return total + store->size();
    });
}

vector<IDataSource::Held> CombinedSource::held() const {
    vector<Held> found;
    map<string, size_t> places;

    for (const auto& store : m_sources) {
        for (auto& object : store->held()) {
            const auto [place, is_new] =
                places.emplace(object.identifier.to_string(), found.size());

            if (is_new) {
                found.push_back(std::move(object));
            } else {
                found.at(place->second).size += object.size;
            }
        }
    }

    return found;
}

IDataSource::Identifiers CombinedSource::starting_with(const HashPrefix& prefix) const {
    Identifiers found;
    set<string> named;

    for (const auto& store : m_sources) {
        for (auto& identifier : store->starting_with(prefix)) {
            if (named.insert(identifier.to_string()).second) {
                found.push_back(std::move(identifier));
            }
        }
    }

    return found;
}

} // namespace storage
