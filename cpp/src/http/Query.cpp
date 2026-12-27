#include "Query.hpp"

#include <cstddef>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using std::istream;
using std::nullopt;
using std::optional;
using std::ostream;
using std::size_t;
using std::string;
using std::string_view;
using std::vector;

namespace http {

string& Query::operator[](string_view key) {
    for (auto& [name, value] : m_parameters) {
        if (name == key) {
            return value;
        }
    }

    m_parameters.emplace_back(string(key), string());
    return m_parameters.back().second;
}

const vector<std::pair<string, string>>& Query::items() const noexcept {
    return m_parameters;
}

vector<string_view> Query::all(string_view key) const {
    vector<string_view> values;

    for (const auto& [name, value] : m_parameters) {
        if (name == key) {
            values.push_back(value);
        }
    }

    return values;
}

optional<string_view> Query::first(string_view key) const {
    for (const auto& [name, value] : m_parameters) {
        if (name == key) {
            return value;
        }
    }

    return nullopt;
}

void Query::set(string_view key, string_view value) {
    bool found = false;

    for (auto entry = m_parameters.begin(); entry != m_parameters.end();) {
        if (entry->first == key) {
            if (!found) {
                entry->second = string(value);
                found = true;
                ++entry;
            } else { // remove duplicates
                entry = m_parameters.erase(entry);
            }
        } else {
            ++entry;
        }
    }

    if (!found) {
        m_parameters.emplace_back(string(key), string(value));
    }
}

void Query::add(string_view key, string_view value) {
    m_parameters.emplace_back(string(key), string(value));
}

void Query::remove(string_view key) {
    for (auto entry = m_parameters.begin(); entry != m_parameters.end();) {
        if (entry->first == key) {
            entry = m_parameters.erase(entry);
        } else {
            ++entry;
        }
    }
}

void Query::clear() noexcept {
    m_parameters.clear();
}

bool Query::empty() const noexcept {
    return m_parameters.empty();
}

Query Query::parse(string_view query_string) {
    Query result;

    // Strip leading '?' if present
    if (!query_string.empty() && '?' == query_string.front()) {
        query_string.remove_prefix(1);
    }

    string_view query = query_string;

    while (!query.empty()) {
        const auto ampersand_position = query.find('&');
        const auto pair = (string_view::npos == ampersand_position)
                              ? query
                              : query.substr(0, ampersand_position);

        if (!pair.empty()) {
            const auto equals_position = pair.find('=');

            if (string_view::npos == equals_position) {
                result.m_parameters.emplace_back(string(pair), string());
            } else {
                result.m_parameters.emplace_back(
                    string(pair.substr(0, equals_position)),
                    string(pair.substr(equals_position + 1)));
            }
        }

        if (string_view::npos == ampersand_position) {
            break;
        }

        query.remove_prefix(ampersand_position + 1);
    }

    return result;
}

string Query::to_string() const {
    string result;

    for (size_t parameter_index = 0; parameter_index < m_parameters.size();
         ++parameter_index) {
        if (parameter_index > 0) {
            result += '&';
        }

        result += m_parameters.at(parameter_index).first;

        // A name alone needs no '='; an empty name does, or it would be lost.
        if (!m_parameters.at(parameter_index).second.empty()
            || m_parameters.at(parameter_index).first.empty()) {
            result += "=" + m_parameters.at(parameter_index).second;
        }
    }

    return result;
}

istream& operator>>(istream& in_stream, Query& query) {
    string line;

    if (!(in_stream >> line)) {
        return in_stream;
    }

    query = Query::parse(line);
    return in_stream;
}

ostream& operator<<(ostream& out_stream, const Query& query) {
    out_stream << query.to_string();
    return out_stream;
}

} // namespace http
